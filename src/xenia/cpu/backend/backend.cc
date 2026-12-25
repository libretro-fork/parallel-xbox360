/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/backend/backend.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>

#include "xenia/base/byte_order.h"
#include "xenia/base/cvar.h"
#include "xenia/base/debugging.h"
#include "xenia/base/logging.h"
#include "xenia/base/threading.h"
#include "xenia/cpu/hir/opcodes.h"
#include "xenia/cpu/ppc/ppc_context.h"
#include "xenia/cpu/thread_state.h"

DEFINE_bool(debugprint_trap_log, false,
            "Log debugprint traps to the active debugger", "CPU");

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
    std::chrono::steady_clock::time_point time;
    uint64_t registers[32];
    uint8_t frame[256];
  };
  static thread_local Look last;
  // Work takes longer, a turn of waiting a fraction of it.
  constexpr std::chrono::microseconds kLongestTurn(5);

  auto* context = reinterpret_cast<ppc::PPCContext_s*>(raw_context);
  static_assert(sizeof(last.registers) == sizeof(context->r));
  // What the loop and its callers have on the stack, in a page that is there.
  const uint32_t stack_pointer = uint32_t(context->r[1]);
  const size_t frame_size =
      std::min<size_t>(sizeof(last.frame), 0x1000 - (stack_pointer & 0xFFF));
  const auto* frame = context->TranslateVirtual<const uint8_t*>(stack_pointer);
  const auto time = std::chrono::steady_clock::now();
  const bool known = last.context == context;
  if (known && time - last.time < kLongestTurn * hir::kIdleTurnsBetweenOffers &&
      !std::memcmp(last.registers, context->r, sizeof(last.registers)) &&
      !std::memcmp(last.frame, frame, frame_size)) {
    context->idle_turns = uint8_t(-hir::kIdleTurnsBetweenOffers);
    last.compare_next = false;
    idle_turn_handler(raw_context);
    last.time = std::chrono::steady_clock::now();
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
  if (cvars::debugprint_trap_log) {
    debugging::DebugPrint("(DebugPrint) {}", message);
  }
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

}  // namespace backend
}  // namespace cpu
}  // namespace xe
