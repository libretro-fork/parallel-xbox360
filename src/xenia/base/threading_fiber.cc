/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <functional>
#include <memory>
#include <utility>

#include "xenia/base/assert.h"
#include "xenia/base/logging.h"
#include "xenia/base/platform.h"
#include "xenia/base/threading.h"

#include "libretro/core_fiber_context.h"
#include "libretro/core_fiber_stack.h"

namespace xe {
namespace threading {

namespace {

class LibcoFiber : public Fiber {
 public:
  LibcoFiber(const xe_fiber_stack& stack, std::function<void()> start_routine)
      : entry_(std::move(start_routine)) {
    context_.owner = this;
    stack_ = stack;
    ResetContext();
  }

  LibcoFiber() {
    context_.owner = this;
    xe_fiber_context_adopt(&context_);
  }

  ~LibcoFiber() override {
    xe_fiber_context_destroy(&context_);
    xe_fiber_stack_free(&stack_);
  }

  void SwitchTo() override {
    assert_not_null(GetCurrentFiber());
    assert_true(GetCurrentFiber() != this);
    assert_false(context_.finished);
    xe_fiber_context_switch(&context_);
  }

  void SetTerminated() override { context_.finished = 1; }

  void Restart() override {
    assert_true(stack_.base != nullptr);
    assert_true(GetCurrentFiber() != this);
    ResetContext();
  }

 private:
  void ResetContext() {
    const int initialized = xe_fiber_context_reset(
        &context_, stack_.end, static_cast<char*>(stack_.end) - stack_.usable,
        &LibcoFiber::EntryTrampoline);
    assert_true(initialized != 0);
    (void)initialized;
  }

  static void EntryTrampoline() {
    auto* self = static_cast<LibcoFiber*>(GetCurrentFiber());
    self->entry_();
  }

  std::function<void()> entry_;
  xe_fiber_context context_{};
  xe_fiber_stack stack_{};
};

}  // namespace

std::unique_ptr<Fiber> Fiber::Create(CreationParameters params,
                                     std::function<void()> start_routine) {
  xe_fiber_stack_set_report([](size_t size, const void* address) {
    XELOGE("Fiber stack overflow: {} KiB stack exhausted, fault at {:X}",
           size / 1024, reinterpret_cast<uintptr_t>(address));
  });
  xe_fiber_stack stack;
  if (!xe_fiber_stack_new(&stack, params.stack_size)) {
    // No stack, no fiber: that is up to whoever asked.
    XELOGE("No memory for a fiber's stack");
    return nullptr;
  }
  return std::make_unique<LibcoFiber>(stack, std::move(start_routine));
}

std::unique_ptr<Fiber> Fiber::CreateFromThread() {
  auto fiber = std::make_unique<LibcoFiber>();
  return fiber;
}

Fiber* Fiber::GetCurrentFiber() {
  return static_cast<Fiber*>(xe_fiber_context_current_owner());
}

void Fiber::ShutdownStackHandling() {
  if (const unsigned count = xe_fiber_stacks_stop()) {
    XELOGE("Fiber stack handling stopped with {} retired stack owners", count);
  }
}

bool Fiber::IsStackOverflowFault(const void* address) {
  return xe_fiber_stack_overflowed(address) != 0;
}

}  // namespace threading
}  // namespace xe
