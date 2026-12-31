/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/threading.h"

#include <exception>
#if defined(__GLIBCXX__) && !XE_PLATFORM_WIN32
#include <cxxabi.h>
#endif

#include "xenia/base/logging.h"

namespace xe {
namespace threading {

uint32_t logical_processor_count() {
  static uint32_t value = 0;
  if (!value) {
    value = std::thread::hardware_concurrency();
  }
  return value;
}

// What a sleep waits for.
static xe_waitable never;

// Before main() or the end of loading, and so before anyone waits.
static const bool waits_started = [] {
  xe_waitables_start();
  xe_waitable_init_event(&never, true, false);
  return true;
}();

static WaitResult ResultOf(int result) {
  switch (result) {
    case XE_WAIT_DONE:
      return WaitResult::kSuccess;
    case XE_WAIT_TIMEOUT:
      return WaitResult::kTimeout;
    case XE_WAIT_ALERTED:
      return WaitResult::kUserCallback;
    default:
      return WaitResult::kFailed;
  }
}

// -1 for as long as it takes.
static int64_t WaitTime(uint64_t timeout_ms) {
  return timeout_ms > uint64_t(INT64_MAX) ? -1 : int64_t(timeout_ms);
}

static void AfterWait(const WaitHandle* handle) {
  // It says that it ended before it is gone.
  if (handle->thread()) {
    xe_host_thread_join(handle->thread());
  }
}

WaitResult Wait(WaitHandle* wait_handle, bool is_alertable,
                uint64_t timeout_ms) {
  const int result =
      xe_waitable_wait(wait_handle->waitable(), WaitTime(timeout_ms),
                       is_alertable ? xe_host_thread_alert() : nullptr);
  if (result == XE_WAIT_DONE) {
    AfterWait(wait_handle);
  }
  return ResultOf(result);
}

std::pair<WaitResult, size_t> WaitMultiple(WaitHandle* wait_handles[],
                                           size_t wait_handle_count,
                                           bool wait_all, bool is_alertable,
                                           uint64_t timeout_ms) {
  if (!wait_handle_count || wait_handle_count > XE_WAITABLE_MOST) {
    return std::make_pair(WaitResult::kFailed, size_t(0));
  }
  xe_waitable* list[XE_WAITABLE_MOST];
  for (size_t i = 0; i < wait_handle_count; ++i) {
    list[i] = wait_handles[i]->waitable();
  }
  unsigned index;
  const int result = xe_waitable_wait_many(
      list, unsigned(wait_handle_count), wait_all, WaitTime(timeout_ms),
      is_alertable ? xe_host_thread_alert() : nullptr, &index);
  if (result == XE_WAIT_DONE) {
    for (size_t i = wait_all ? 0 : index;
         i < (wait_all ? wait_handle_count : index + 1); ++i) {
      AfterWait(wait_handles[i]);
    }
  }
  return std::make_pair(ResultOf(result), size_t(index));
}

SleepResult AlertableSleep(uint64_t ms) {
  return xe_waitable_wait(&never, WaitTime(ms), xe_host_thread_alert()) ==
                 XE_WAIT_ALERTED
             ? SleepResult::kAlerted
             : SleepResult::kSuccess;
}

void Event::Pulse() {
  if (xe_waitable_set(&event_)) {
    // Those it woke have to find it signaled.
    MaybeYield();
    NanoSleep(10000);
  }
  Reset();
}

void set_name(const std::string& name) {
  xe_host_thread_name_self(name.c_str());
}

static void RunRoutine(void* userdata) {
  // Freed first: a thread that ends itself does not come back here.
  std::function<void()> routine;
  {
    std::unique_ptr<std::function<void()>> given(
        static_cast<std::function<void()>*>(userdata));
    routine = std::move(*given);
  }
  try {
    routine();
  }
#if defined(__GLIBCXX__) && !XE_PLATFORM_WIN32
  // What pthread_exit unwinds with.
  catch (abi::__forced_unwind&) {
    throw;
  }
#endif
  catch (const std::exception& e) {
    XELOGE("Host thread ended by an uncaught exception: {}", e.what());
  } catch (...) {
    XELOGE("Host thread ended by an unknown exception");
  }
}

std::unique_ptr<Thread> Thread::Create(CreationParameters params,
                                       std::function<void()> start_routine) {
  auto routine =
      std::make_unique<std::function<void()>>(std::move(start_routine));
  xe_host_thread* const thread = xe_host_thread_start(
      RunRoutine, routine.get(), params.stack_size, params.create_suspended);
  if (!thread) {
    XELOGE("The host has no thread with a stack of {} bytes",
           params.stack_size);
    return nullptr;
  }
  routine.release();
  return std::unique_ptr<Thread>(new Thread(thread));
}

thread_local uint32_t current_thread_id_ = UINT_MAX;
void set_current_thread_id(uint32_t id) { current_thread_id_ = id; }

}  // namespace threading
}  // namespace xe
