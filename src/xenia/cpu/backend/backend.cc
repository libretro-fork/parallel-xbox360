/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/backend/backend.h"
#include "libretro/core_clock.h"

#include <algorithm>
#include <cstring>
#include <string>

#include "xenia/base/byte_order.h"
#include "xenia/base/cvar.h"
#include "xenia/base/debugging.h"
#include "xenia/base/logging.h"
#include "xenia/base/threading.h"
#include "xenia/cpu/backend/code_cache.h"
#include "xenia/cpu/hir/opcodes.h"
#include "xenia/cpu/ppc/ppc_context.h"
#include "xenia/cpu/thread_state.h"
#include "xenia/cpu/xex_module.h"

namespace xe {
namespace cpu {
namespace backend {

Backend::Backend() { std::memset(&machine_info_, 0, sizeof(machine_info_)); }
Backend::~Backend() = default;

bool Backend::Initialize(Processor* processor) {
  processor_ = processor;
  return true;
}

void* Backend::AllocThreadData() { return nullptr; }

void Backend::FreeThreadData(void* thread_data) {}

void (*preempt_yield_handler)(void* raw_context) = nullptr;

static void OfferProcessor(void*) { xe::threading::MaybeYield(); }
void (*idle_turn_handler)(void* raw_context) = OfferProcessor;

void LookAtIdleTurn(void* raw_context) {
  // The last turn looked at on this host thread. The one after it is looked at
  // next, so the guest thread is rarely another; if it is, this starts again.
  struct Look {
    const void* context;
    bool compare_next;
    uint64_t time;
    uint64_t registers[32];
    uint8_t frame[256];
  };
  static thread_local Look last;
  // Work takes longer, a turn of waiting a fraction of it.
  constexpr uint64_t kLongestTurn = 5000;

  auto* context = reinterpret_cast<ppc::PPCContext_s*>(raw_context);
  static_assert(sizeof(last.registers) == sizeof(context->r));
  // What the loop and its callers have on the stack, in a page that is there.
  const uint32_t stack_pointer = uint32_t(context->r[1]);
  const size_t frame_size =
      std::min<size_t>(sizeof(last.frame), 0x1000 - (stack_pointer & 0xFFF));
  const auto* frame = context->TranslateVirtual<const uint8_t*>(stack_pointer);
  const uint64_t time = xe_clock_ns();
  const bool known = last.context == context;
  if (known && time - last.time < kLongestTurn * hir::kIdleTurnsBetweenOffers &&
      !std::memcmp(last.registers, context->r, sizeof(last.registers)) &&
      !std::memcmp(last.frame, frame, frame_size)) {
    context->idle_turns = uint8_t(-hir::kIdleTurnsBetweenOffers);
    last.compare_next = false;
    idle_turn_handler(raw_context);
    last.time = xe_clock_ns();
    return;
  }
  if (known && last.compare_next) {
    // One turn on and something is different: work. Not again for a while.
    last.context = nullptr;
    context->idle_turns = 0;
    return;
  }
  last.context = context;
  last.compare_next = true;
  std::memcpy(last.registers, context->r, sizeof(last.registers));
  std::memcpy(last.frame, frame, frame_size);
  last.time = time;
  context->idle_turns = 255;
}

uint64_t TrapDebugPrint(void* raw_context) {
  auto thread_state =
      reinterpret_cast<ppc::PPCContext_s*>(raw_context)->thread_state;
  uint32_t str_ptr = uint32_t(thread_state->context()->r[3]);
  uint32_t str_length = uint32_t(thread_state->context()->r[4]);
  auto str = thread_state->memory()->TranslateVirtual<const char*>(str_ptr);
  std::string message(str, str_length);
  XELOGD("(DebugPrint) {}", message);
  return 0;
}

uint32_t Backend::ReservedLoad32(ppc::PPCContext* context, uint32_t address) {
  return xe::byte_swap(*context->TranslateVirtual<uint32_t*>(address));
}

uint64_t Backend::ReservedLoad64(ppc::PPCContext* context, uint32_t address) {
  return xe::byte_swap(*context->TranslateVirtual<uint64_t*>(address));
}

bool Backend::ReservedStore32(ppc::PPCContext* context, uint32_t address,
                              uint32_t value) {
  *context->TranslateVirtual<uint32_t*>(address) = xe::byte_swap(value);
  return true;
}

bool Backend::ReservedStore64(ppc::PPCContext* context, uint32_t address,
                              uint64_t value) {
  *context->TranslateVirtual<uint64_t*>(address) = xe::byte_swap(value);
  return true;
}

void Backend::RecordMmioInstruction(void* backend, void* host_pc) {
  const uint64_t pc = reinterpret_cast<uint64_t>(host_pc);
  GuestFunction* function =
      static_cast<Backend*>(backend)->code_cache()->LookupFunction(pc);
  auto* module =
      function ? dynamic_cast<XexModule*>(function->module()) : nullptr;
  if (!module) {
    return;
  }
  if (InfoCacheFlags* flags = module->GetInstructionAddressFlags(
          function->MapMachineCodeToGuestAddress(pc))) {
    xe_ic_flags_set(flags, XE_IC_FLAG_MMIO);
  }
}

}  // namespace backend
}  // namespace cpu
}  // namespace xe
