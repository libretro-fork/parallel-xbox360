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

#include "libretro/core_timer_queue.h"

// The one timer queue there is, made when it is first used. What it does is in
// libretro/core_timer_queue.h.

namespace xe::threading {

// Called after timer users stop, before a core DLL is unloaded.
void ShutdownTimerQueue();
bool PauseTimerQueueForState(int64_t timeout_us);
void ResumeTimerQueueFromState();
// Ends every timer there is. Not from a timer.
void DisarmAllTimers();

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

// Calls back in |delay_us|, then every |interval_us| unless that is 0. See
// xe_timer_queue_add. None without memory.
TimerRef QueueTimer(TimerCallback callback, void* userdata, int64_t delay_us,
                    int64_t interval_us = 0);
}  // namespace xe::threading

#endif
