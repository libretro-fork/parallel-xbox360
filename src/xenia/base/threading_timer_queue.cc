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

#include <mutex>

#include "xenia/base/threading.h"

namespace xe {
namespace threading {

// No worker may start under the Windows DLL loader lock.
static std::mutex timer_queue_mutex;
static retro_atomic_ptr_t timer_queue = nullptr;

static xe_timer_queue* ReadyTimerQueue() {
  return static_cast<xe_timer_queue*>(
      retro_atomic_load_acquire_ptr(&timer_queue));
}

static xe_timer_queue* GetTimerQueue() {
  if (xe_timer_queue* const ready = ReadyTimerQueue()) {
    return ready;
  }
  std::lock_guard<std::mutex> lock(timer_queue_mutex);
  xe_timer_queue* queue = ReadyTimerQueue();
  if (!queue) {
    queue = xe_timer_queue_new([]() { set_name("xe::threading::TimerQueue"); });
    retro_atomic_store_release_ptr(&timer_queue, queue);
  }
  return queue;
}

void ShutdownTimerQueue() {
  xe_timer_queue* stopped;
  {
    std::lock_guard<std::mutex> lock(timer_queue_mutex);
    stopped = ReadyTimerQueue();
    retro_atomic_store_release_ptr(&timer_queue, nullptr);
  }
  // Outside of the lock, so an in-flight callback can finish.
  xe_timer_queue_free(stopped);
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

TimerRef QueueTimer(TimerCallback callback, void* userdata, int64_t delay_us,
                    int64_t interval_us) {
  xe_timer_queue* const queue = GetTimerQueue();
  return queue ? TimerRef(xe_timer_queue_add(queue, callback, userdata,
                                             delay_us, interval_us))
               : TimerRef();
}

}  // namespace threading
}  // namespace xe
