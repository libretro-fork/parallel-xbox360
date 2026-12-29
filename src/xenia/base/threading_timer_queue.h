/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_THREADING_TIMER_QUEUE_H_
#define XENIA_BASE_THREADING_TIMER_QUEUE_H_

#include <chrono>

#include "libretro/core_timer_queue.h"

// The one timer queue there is, made when it is first used. What it does is in
// libretro/core_timer_queue.h.

namespace xe::threading {

using TimerClock = std::chrono::steady_clock;

// Called after timer users stop, before a core DLL is unloaded.
void ShutdownTimerQueue();
bool PauseTimerQueueForState(int64_t timeout_us);
void ResumeTimerQueueFromState();

// A timer of the queue, or none. Letting go of it does not end it.
class TimerRef {
 public:
  TimerRef() = default;
  explicit TimerRef(xe_timer* timer) : timer_(timer) {}
  TimerRef(const TimerRef& other) : timer_(other.timer_) {
    if (timer_) xe_timer_retain(timer_);
  }
  TimerRef(TimerRef&& other) noexcept : timer_(other.timer_) {
    other.timer_ = nullptr;
  }
  TimerRef& operator=(TimerRef other) noexcept {
    xe_timer* const timer = timer_;
    timer_ = other.timer_;
    other.timer_ = timer;
    return *this;
  }
  ~TimerRef() {
    if (timer_) xe_timer_release(timer_);
  }

  explicit operator bool() const { return timer_ != nullptr; }
  // No callback runs after this. See xe_timer_disarm.
  void Disarm() const {
    if (timer_) xe_timer_disarm(timer_);
  }

 private:
  xe_timer* timer_ = nullptr;
};

using TimerCallback = void (*)(void* userdata);

// None without memory.
TimerRef QueueTimerOnce(TimerCallback callback, void* userdata,
                        TimerClock::time_point due);

// Callback is first executed at due, then again repeatedly after interval
// passes (unless interval == 0). The first callback will be scheduled at
// `max(now() - interval, due)` to mitigate callback flooding.
TimerRef QueueTimerRecurring(TimerCallback callback, void* userdata,
                             TimerClock::time_point due,
                             TimerClock::duration interval);
}  // namespace xe::threading

#endif
