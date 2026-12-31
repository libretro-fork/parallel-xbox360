/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xtimer.h"

#include <mutex>

#include "libretro/core_clock.h"
#include "xenia/base/logging.h"
#include "xenia/base/mutex.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_threading.h"
#include "xenia/kernel/xthread.h"

namespace xe {
namespace kernel {

// The timers there are.
static std::mutex& LiveTimersLock() {
  // Leaked so it outlives static destruction.
  static auto* const lock = new std::mutex;
  return *lock;
}
static XTimer* live_timers = nullptr;

XTimer::XTimer(KernelState* kernel_state, bool host_object)
    : XObject(kernel_state, kObjectType, host_object) {
  std::lock_guard<std::mutex> lock(LiveTimersLock());
  next_live_ = live_timers;
  if (next_live_) {
    next_live_->previous_live_ = this;
  }
  live_timers = this;
}

XTimer::~XTimer() {
  {
    std::lock_guard<std::mutex> lock(LiveTimersLock());
    (previous_live_ ? previous_live_->next_live_ : live_timers) = next_live_;
    if (next_live_) {
      next_live_->previous_live_ = previous_live_;
    }
  }
  timer_.Disarm();
  RemoveApc();
  memory()->SystemHeapFree(apc_ptr_);
}

void XTimer::Initialize(uint32_t timer_type) {
  // NotificationTimer, or else SynchronizationTimer.
  assert_true(timer_type <= 1);
  signal_.Initialize(timer_type == 0, false);
}

void XTimer::InitializeNative(void* native_ptr,
                              const X_DISPATCH_HEADER* header) {
  Initialize(header->type == X_OBJECT_TYPES::TimerSynchronizationObject ? 1
                                                                        : 0);
  SetNativePointer(memory()->HostToGuestVirtual(native_ptr), true);
}

void XTimer::CancelAll() {
  // Global lock first, as ~XTimer is entered holding it.
  auto global_lock = xe::global_critical_region::AcquireDirect();
  std::lock_guard<std::mutex> lock(LiveTimersLock());
  for (XTimer* timer = live_timers; timer; timer = timer->next_live_) {
    timer->Cancel();
  }
}

X_STATUS XTimer::SetTimer(int64_t due_time, uint32_t period_ms,
                          uint32_t routine, uint32_t routine_arg, bool resume,
                          uint32_t dpc) {
  std::lock_guard<std::mutex> lock(timer_lock_);

  // The console expires timers only on its 1 ms clock tick and counts a
  // relative due time from the last tick. An expiry rounds up to a tick and one
  // already due at the last tick fires at once.
  constexpr uint64_t kClockTick = 10000;
  const uint64_t now = xe_guest_system_time();
  const uint64_t last_tick = now - now % kClockTick;
  const uint64_t due = due_time < 0
                           ? last_tick + (0 - static_cast<uint64_t>(due_time))
                           : static_cast<uint64_t>(due_time);
  uint64_t expiry = now;
  if (due > last_tick) {
    expiry = (due + kClockTick - 1) / kClockTick * kClockTick;
  }
  // A date long past is now.
  const uint64_t delay = expiry > now ? expiry - now : 0;

  // The previous expiry must not be able to queue the APC while it is reused.
  timer_.Disarm();
  RemoveApc();
  // KeSetTimer clears the signal state.
  signal_.Reset();

  if (routine) {
    if (!apc_ptr_) {
      apc_ptr_ = memory()->SystemHeapAlloc(XAPC::kSize);
      if (!apc_ptr_) {
        return X_STATUS_NO_MEMORY;
      }
    }
    apc_thread_ = retain_object(XThread::GetCurrentThread());
    xboxkrnl::xeKeInitializeApc(memory()->TranslateVirtual<XAPC*>(apc_ptr_),
                                apc_thread_->guest_object(),
                                XAPC::kOwnedKernelRoutine, 0, routine, 1,
                                routine_arg);
  }
  dpc_ = dpc;
  periodic_ = period_ms != 0;
  // Rounded up, so that it is never early.
  timer_ = xe::threading::QueueTimer(
      [](void* timer) { static_cast<XTimer*>(timer)->Expire(); }, this,
      int64_t(delay / 10 + (delay % 10 != 0)), int64_t(period_ms) * 1000);

  if (resume) {
    XThread::SetLastError(X_ERROR_NOT_SUPPORTED);
    return X_STATUS_TIMER_RESUME_IGNORED;
  }

  return timer_ ? X_STATUS_SUCCESS : X_STATUS_UNSUCCESSFUL;
}

void XTimer::Expire() {
  if (const uint32_t native = guest_object()) {
    // Signal the guest KTIMER. A one-shot expiry also leaves the timer queue.
    // Before anyone is woken, who may look at it or set it again.
    auto header = memory()->TranslateVirtual<X_DISPATCH_HEADER*>(native);
    header->signal_state = 1;
    if (!periodic_) {
      header->inserted = 0;
    }
  }
  // Signal and unwait cooperative waiters, as the timer DPC does.
  signal_.Set();
  if (dpc_ || apc_thread_) {
    // The time it expired at is the system arguments of either.
    const uint64_t time = xe_guest_system_time();
    const uint32_t low = uint32_t(time), high = uint32_t(time >> 32);
    if (dpc_) {
      kernel_state()->QueueDpc(dpc_, low, high);
    }
    if (apc_thread_) {
      // Its routine is executed on the thread that set the timer.
      apc_thread_->InsertOwnedApc(apc_ptr_, low, high);
    }
  }
  WakeCooperativeWaiters();
}

X_STATUS XTimer::Cancel() {
  std::lock_guard<std::mutex> lock(timer_lock_);
  timer_.Disarm();
  RemoveApc();
  return X_STATUS_SUCCESS;
}

void XTimer::RemoveApc() {
  if (apc_thread_) {
    apc_thread_->RemoveOwnedApc(apc_ptr_);
    apc_thread_.reset();
  }
}

}  // namespace kernel
}  // namespace xe
