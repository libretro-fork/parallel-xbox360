/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/threading_timer_queue.h"

#include <retro_atomic.h>

#include "xenia/base/threading.h"

namespace xe {
namespace threading {

// Made when it is first used: no worker may start under the Windows DLL loader
// lock.
static retro_atomic_ptr_t timer_queue = nullptr;

static xe_timer_queue* ReadyTimerQueue() {
  return static_cast<xe_timer_queue*>(
      retro_atomic_load_acquire_ptr(&timer_queue));
}

static xe_timer_queue* GetTimerQueue() {
  if (xe_timer_queue* const ready = ReadyTimerQueue()) {
    return ready;
  }
  xe_timer_queue* const queue =
      xe_timer_queue_new([]() { set_name("xe::threading::TimerQueue"); });
  if (queue && !retro_atomic_cas_ptr(&timer_queue, nullptr, queue)) {
    // Somebody else was first.
    xe_timer_queue_free(queue);
  }
  return ReadyTimerQueue();
}

void ShutdownTimerQueue() {
  xe_timer_queue_free(static_cast<xe_timer_queue*>(
      retro_atomic_exchange_ptr(&timer_queue, nullptr)));
}

bool PauseTimerQueueForState(int64_t timeout_us) {
  xe_timer_queue* const queue = ReadyTimerQueue();
  return !queue || xe_timer_queue_pause(queue, timeout_us);
}

void ResumeTimerQueueFromState() {
  if (xe_timer_queue* const queue = ReadyTimerQueue()) {
    xe_timer_queue_resume(queue);
  }
}

void DisarmAllTimers() {
  if (xe_timer_queue* const queue = ReadyTimerQueue()) {
    xe_timer_queue_disarm_all(queue, 10000000);
  }
}

TimerRef QueueTimer(TimerCallback callback, void* userdata, int64_t delay_us,
                    int64_t interval_us) {
  xe_timer_queue* const queue = GetTimerQueue();
  return queue ? TimerRef(xe_timer_queue_add(queue, callback, userdata,
                                             delay_us, interval_us))
               : TimerRef();
}

}  // namespace threading
}  // namespace xe
