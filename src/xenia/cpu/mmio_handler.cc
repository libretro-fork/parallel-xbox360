/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2014 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/mmio_handler.h"

#include "libretro/core_host_fault.h"
#include "libretro/core_load_store.h"
#include "xenia/base/assert.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/memory.h"
#include "xenia/base/platform.h"

namespace xe {
namespace cpu {

MMIOHandler* MMIOHandler::global_handler_ = nullptr;

std::unique_ptr<MMIOHandler> MMIOHandler::Install(
    uint8_t* virtual_membase, uint8_t* physical_membase, uint8_t* membase_end,
    HostToGuestVirtual host_to_guest_virtual,
    const void* host_to_guest_virtual_context,
    AccessViolationCallback access_violation_callback,
    void* access_violation_callback_context,
    MmioAccessRecordCallback record_mmio_callback, void* record_mmio_context) {
  // There can be only one handler at a time.
  assert_null(global_handler_);
  if (global_handler_) {
    return nullptr;
  }

  auto handler = std::unique_ptr<MMIOHandler>(new MMIOHandler(
      virtual_membase, physical_membase, membase_end, host_to_guest_virtual,
      host_to_guest_virtual_context, access_violation_callback,
      access_violation_callback_context, record_mmio_callback,
      record_mmio_context));

  if (!xe_fault_install(OnFaultThunk, handler.get())) {
    XELOGE("The host does not let the core see its memory faults");
    return nullptr;
  }

  global_handler_ = handler.get();
  return handler;
}

MMIOHandler::MMIOHandler(uint8_t* virtual_membase, uint8_t* physical_membase,
                         uint8_t* membase_end,
                         HostToGuestVirtual host_to_guest_virtual,
                         const void* host_to_guest_virtual_context,
                         AccessViolationCallback access_violation_callback,
                         void* access_violation_callback_context,
                         MmioAccessRecordCallback record_mmio_callback,
                         void* record_mmio_context)
    : virtual_membase_(virtual_membase),
      physical_membase_(physical_membase),
      memory_end_(membase_end),
      host_to_guest_virtual_(host_to_guest_virtual),
      host_to_guest_virtual_context_(host_to_guest_virtual_context),
      access_violation_callback_(access_violation_callback),
      access_violation_callback_context_(access_violation_callback_context),
      record_mmio_callback_(record_mmio_callback),
      record_mmio_context_(record_mmio_context) {}

MMIOHandler::~MMIOHandler() {
  xe_fault_uninstall(OnFaultThunk, this);

  assert_true(global_handler_ == this);
  global_handler_ = nullptr;
}

bool MMIOHandler::RegisterRange(uint32_t virtual_address, uint32_t mask,
                                uint32_t size, void* context,
                                MMIOReadCallback read_callback,
                                MMIOWriteCallback write_callback) {
  const size_t count = mapped_range_count_.load(std::memory_order_relaxed);
  if (count == xe::countof(mapped_ranges_)) {
    assert_always("Too many MMIO ranges");
    return false;
  }
  mapped_ranges_[count] = {virtual_address, mask,          size,
                           context,         read_callback, write_callback};
  mapped_range_count_.store(count + 1, std::memory_order_release);
  return true;
}

MMIORange* MMIOHandler::LookupRange(uint32_t virtual_address) {
  const size_t count = mapped_range_count_.load(std::memory_order_acquire);
  for (size_t i = 0; i < count; ++i) {
    if ((virtual_address & mapped_ranges_[i].mask) ==
        mapped_ranges_[i].address) {
      return &mapped_ranges_[i];
    }
  }
  return nullptr;
}

int MMIOHandler::OnFaultThunk(xe_host_fault* fault, void* data) {
  return reinterpret_cast<MMIOHandler*>(data)->OnFault(fault);
}

bool MMIOHandler::OnFault(xe_host_fault* fault) {
  if (fault->kind != XE_FAULT_ACCESS || fault->access == XE_FAULT_OTHER) {
    // Nothing that was to be read or written.
    return false;
  }
  const bool is_write = fault->access == XE_FAULT_WRITES;
  void* const host_address = reinterpret_cast<void*>(fault->address);
  // No MMIO range applies to the user mode views. The memory callback takes
  // their faults, write watches included.
  const uint64_t user_membase =
      uint64_t(user_membase_.load(std::memory_order_relaxed));
  if (user_membase && fault->address - user_membase < 0x100000000ull) {
    return access_violation_callback_ &&
           access_violation_callback_(global_critical_region_.Acquire(),
                                      access_violation_callback_context_,
                                      host_address, is_write, fault);
  }
  if (fault->address < uint64_t(virtual_membase_) ||
      fault->address > uint64_t(memory_end_)) {
    // Quick kill anything outside our mapping.
    return false;
  }

  const MMIORange* range = nullptr;
  uint32_t guest_address = 0;
  if (fault->address < uint64_t(physical_membase_)) {
    guest_address =
        host_to_guest_virtual_(host_to_guest_virtual_context_, host_address);
    range = LookupRange(guest_address);
  }
  if (!range) {
    // A watch, or an actual violation. The callback finds from its own state
    // that another thread has already cleared the watch of a page.
    if (access_violation_callback_ &&
        access_violation_callback_(global_critical_region_.Acquire(),
                                   access_violation_callback_context_,
                                   host_address, is_write, fault)) {
      return true;
    }
#if XE_PLATFORM_WIN32
    // Only then is the host asked whether the page is protected at all any
    // more. That looks at every page after it that is protected alike, with the
    // lock held, and in a signal handler it cannot be done.
    auto lock = global_critical_region_.Acquire();
    return xe_host_memory_allows(host_address, is_write) != 0;
#else
    return false;
#endif
  }

  const uint64_t pc = xe_fault_pc(fault);
  xe_load_store access;
#if XE_ARCH_AMD64
  const bool decoded =
      xe_decode_x64(reinterpret_cast<const uint8_t*>(pc), &access);
#elif XE_ARCH_ARM64
  const bool decoded =
      xe_decode_arm64(*reinterpret_cast<const uint32_t*>(pc), &access);
#else
#error No decoding of loads and stores for the target CPU architecture.
#endif
  if (!decoded) {
    XELOGE("Unable to decode MMIO load or store instruction at {:X}", pc);
    assert_always("Unknown MMIO instruction type");
    return false;
  }
  if (access.loads) {
    const uint32_t first =
        range->read(nullptr, range->callback_context, guest_address);
    const uint32_t second = access.size == 8
                                ? range->read(nullptr, range->callback_context,
                                              guest_address + sizeof(uint32_t))
                                : 0;
    const uint64_t value =
        xe_value_from_words(first, second, access.size, access.swaps);
#if XE_ARCH_ARM64
    if (access.value == XE_VALUE_VECTOR) {
      xe_fault_set_vector(fault, access.index, value);
    } else
#endif
        if (access.value == XE_VALUE_REGISTER) {
      xe_fault_set_register(fault, access.index, value);
    }
  } else {
    uint64_t value = access.constant;
#if XE_ARCH_ARM64
    if (access.value == XE_VALUE_VECTOR) {
      value = xe_fault_vector(fault, access.index);
    }
#endif
    if (access.value == XE_VALUE_REGISTER) {
      value = xe_fault_register(fault, access.index);
    }
    uint32_t words[2];
    xe_words_from_value(value, access.size, access.swaps, words);
    range->write(nullptr, range->callback_context, guest_address, words[0]);
    if (access.size == 8) {
      range->write(nullptr, range->callback_context,
                   guest_address + sizeof(uint32_t), words[1]);
    }
  }
  if (access.advance) {
    // After the value, which may have been for the same register.
    xe_fault_set_register(
        fault, access.base,
        xe_fault_register(fault, access.base) + int64_t(access.advance));
  }

  if (record_mmio_callback_) {
    // record that the guest address corresponding to the faulting instructions'
    // host address reads/writes mmio. we can backpropagate this info on future
    // compilations
    record_mmio_callback_(record_mmio_context_, reinterpret_cast<void*>(pc));
  }

  // On with the next instruction.
  xe_fault_set_pc(fault, pc + access.length);
  return true;
}

}  // namespace cpu
}  // namespace xe
