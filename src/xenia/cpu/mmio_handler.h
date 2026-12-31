/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2014 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_MMIO_HANDLER_H_
#define XENIA_CPU_MMIO_HANDLER_H_

#include <atomic>
#include <memory>
#include <mutex>

#include "libretro/core_host_fault.h"
#include "xenia/base/mutex.h"
#include "xenia/base/platform.h"

namespace xe {
namespace cpu {

typedef uint32_t (*MMIOReadCallback)(void* ppc_context, void* callback_context,
                                     uint32_t addr);
typedef void (*MMIOWriteCallback)(void* ppc_context, void* callback_context,
                                  uint32_t addr, uint32_t value);
typedef void (*MmioAccessRecordCallback)(void* context,
                                         void* host_insn_address);
struct MMIORange {
  uint32_t address;
  uint32_t mask;
  uint32_t size;
  void* callback_context;
  MMIOReadCallback read;
  MMIOWriteCallback write;
};

// NOTE: only one can exist at a time!
class MMIOHandler {
 public:
  virtual ~MMIOHandler();

  typedef uint32_t (*HostToGuestVirtual)(const void* context,
                                         const void* host_address);
  typedef bool (*AccessViolationCallback)(
      global_unique_lock_type
          global_lock_locked_once,  // not passed by reference with const like
                                    // the others?
      void* context, void* host_address, bool is_write, xe_host_fault* fault);

  // access_violation_callback is called with global_critical_region locked once
  // on the thread, so if multiple threads trigger an access violation in the
  // same page, the callback will be called only once.
  static std::unique_ptr<MMIOHandler> Install(
      uint8_t* virtual_membase, uint8_t* physical_membase, uint8_t* membase_end,
      HostToGuestVirtual host_to_guest_virtual,
      const void* host_to_guest_virtual_context,
      AccessViolationCallback access_violation_callback,
      void* access_violation_callback_context,
      MmioAccessRecordCallback record_mmio_callback, void* record_mmio_context);
  static MMIOHandler* global_handler() { return global_handler_; }

  bool RegisterRange(uint32_t virtual_address, uint32_t mask, uint32_t size,
                     void* context, MMIOReadCallback read_callback,
                     MMIOWriteCallback write_callback);
  MMIORange* LookupRange(uint32_t virtual_address);

  void SetMMIOExceptionRecordingCallback(MmioAccessRecordCallback callback,
                                         void* context) {
    record_mmio_context_ = context;
    record_mmio_callback_ = callback;
  }

  // Faults in the user mode views go straight to the access violation callback.
  void SetUserMembase(uint8_t* user_membase) {
    user_membase_.store(user_membase, std::memory_order_relaxed);
  }

 protected:
  MMIOHandler(uint8_t* virtual_membase, uint8_t* physical_membase,
              uint8_t* membase_end, HostToGuestVirtual host_to_guest_virtual,
              const void* host_to_guest_virtual_context,
              AccessViolationCallback access_violation_callback,
              void* access_violation_callback_context,
              MmioAccessRecordCallback record_mmio_callback,
              void* record_mmio_context);

  static int OnFaultThunk(xe_host_fault* fault, void* data);
  bool OnFault(xe_host_fault* fault);

  uint8_t* virtual_membase_;
  uint8_t* physical_membase_;
  uint8_t* memory_end_;
  std::atomic<uint8_t*> user_membase_{nullptr};

  // Of the GPU, the XMA decoder and the kernel. They are looked at in a fault
  // while there may be more to come.
  MMIORange mapped_ranges_[8] = {};
  std::atomic<size_t> mapped_range_count_{0};

  HostToGuestVirtual host_to_guest_virtual_;
  const void* host_to_guest_virtual_context_;

  AccessViolationCallback access_violation_callback_;
  void* access_violation_callback_context_;
  MmioAccessRecordCallback record_mmio_callback_;

  void* record_mmio_context_;
  static MMIOHandler* global_handler_;

  xe::global_critical_region global_critical_region_;
};

}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_MMIO_HANDLER_H_
