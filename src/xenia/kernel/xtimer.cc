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
  if (timer_) {
    timer_->Cancel();
  }
  RemoveApc();
  memory()->SystemHeapFree(apc_ptr_);
}

void XTimer::Initialize(uint32_t timer_type) {
  assert_false(timer_);
  switch (timer_type) {
    case 0:  // NotificationTimer
      timer_ = xe::threading::Timer::CreateManualResetTimer();
      signal_ = xe::threading::Event::CreateManualResetEvent(false);
      break;
    case 1:  // SynchronizationTimer
      timer_ = xe::threading::Timer::CreateSynchronizationTimer();
      signal_ = xe::threading::Event::CreateAutoResetEvent(false);
      break;
    default:
      assert_always();
      break;
  }
  assert_not_null(timer_);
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
    if (timer->timer_) {
      timer->Cancel();
    }
  }
}

X_STATUS XTimer::SetTimer(int64_t due_time, uint32_t period_ms,
                          uint32_t routine, uint32_t routine_arg, bool resume,
                          uint32_t dpc) {
  using xe::chrono::WinSystemClock;
  using xe::chrono::XSystemClock;

  std::lock_guard<std::mutex> lock(timer_lock_);

  period_ms = Clock::ScaleGuestDurationMillis(period_ms);
  // The console expires timers only on its 1 ms clock tick and counts a
  // relative due time from the last tick. An expiry rounds up to a tick and one
  // already due at the last tick fires at once.
  constexpr uint64_t kClockTick = 10000;
  const uint64_t now = XSystemClock::to_file_time(XSystemClock::now());
  const uint64_t last_tick = now - now % kClockTick;
  const uint64_t due = due_time < 0
                           ? last_tick + (0 - static_cast<uint64_t>(due_time))
                           : static_cast<uint64_t>(due_time);
  uint64_t expiry = now;
  if (due > last_tick) {
    expiry = (due + kClockTick - 1) / kClockTick * kClockTick;
  }
  WinSystemClock::time_point due_tp =
      date::clock_cast<WinSystemClock>(XSystemClock::from_file_time(expiry));

  // Clamp past times before the host timers convert them.
  auto now_wsc = WinSystemClock::now();
  if (due_tp < now_wsc) {
    due_tp = now_wsc;
  }

  // The previous expiry must not be able to queue the APC while it is reused.
  timer_->Cancel();
  RemoveApc();
  if (signal_) {
    // KeSetTimer clears the signal state.
    signal_->Reset();
  }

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
  const bool expires = routine || signal_ || dpc || guest_object();
  const bool result = timer_->Set(
      due_tp, std::chrono::milliseconds(period_ms),
      expires ? [](void* timer) { static_cast<XTimer*>(timer)->Expire(); }
              : xe::threading::TimerCallback(nullptr),
      this);

  if (resume) {
    XThread::SetLastError(X_ERROR_NOT_SUPPORTED);
    return X_STATUS_TIMER_RESUME_IGNORED;
  }

  return result ? X_STATUS_SUCCESS : X_STATUS_UNSUCCESSFUL;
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
  if (signal_) {
    signal_->Set();
  }
  if (dpc_ || apc_thread_) {
    // The time it expired at is the system arguments of either.
    const uint64_t time = xe::Clock::QueryGuestSystemTime();
    const uint32_t low = uint32_t(time), high = uint32_t(time >> 32);
    if (dpc_) {
      kernel_state()->QueueDpc(dpc_, low, high);
    }
    if (apc_thread_) {
      // Its routine is executed on the thread that set the timer.
      apc_thread_->InsertOwnedApc(apc_ptr_, low, high);
    }
  }
  if (signal_) {
    WakeCooperativeWaiters();
  }
}

X_STATUS XTimer::Cancel() {
  std::lock_guard<std::mutex> lock(timer_lock_);
  bool result = timer_->Cancel();
  RemoveApc();
  return result ? X_STATUS_SUCCESS : X_STATUS_UNSUCCESSFUL;
}

void XTimer::RemoveApc() {
  if (apc_thread_) {
    apc_thread_->RemoveOwnedApc(apc_ptr_);
    apc_thread_.reset();
  }
}

}  // namespace kernel
}  // namespace xe
