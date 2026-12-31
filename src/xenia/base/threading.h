/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_THREADING_H_
#define XENIA_BASE_THREADING_H_

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "libretro/core_host_thread.h"
#include "libretro/core_waitable.h"
#include "xenia/base/assert.h"
#include "xenia/base/literals.h"
#include "xenia/base/platform.h"
#include "xenia/base/threading_timer_queue.h"

namespace xe {
namespace threading {

using namespace xe::literals;

// An event that resets itself when Wait() or TryWait() returns, for one waiter.
// Whoever waited may destroy it at once.
class Fence {
 public:
  Fence() { xe_waitable_init_event(&signal_, false, false); }

  void Signal() { xe_waitable_set(&signal_); }
  // Consumes a pending signal and returns true, or returns false.
  bool TryWait() { return xe_waitable_try(&signal_) != 0; }
  void Wait() { xe_waitable_wait(&signal_, -1, nullptr); }

 private:
  xe_waitable signal_;
};

// Returns the total number of logical processors in the host system.
uint32_t logical_processor_count();

// Gets a stable thread-specific ID, but may not be. Use for informative
// purposes only.
uint32_t current_thread_system_id();

void set_current_thread_id(uint32_t id);

// Sets the current thread name.
void set_name(const std::string& name);

// Yields the current thread to the scheduler. Maybe.
void MaybeYield();

// Memory barrier (request - may be ignored).
void SyncMemory();

// Sleeps the current thread for at least as long as the given duration.
void NanoSleep(int64_t ns);
void SleepUs(uint64_t us);
inline void SleepMs(uint64_t ms) { SleepUs(ms * 1000); }
// Like NanoSleep but trades a brief busy-wait tail for sub-millisecond
// precision. Use only where wake-up jitter would miss a frame budget; the
// spin costs CPU.
void NanoSleepPrecise(int64_t ns);

enum class SleepResult {
  kSuccess,
  kAlerted,
};
// Sleeps the current thread for at least as long as the given duration.
// The thread is put in an alertable state and may wake to dispatch user
// callbacks. If this happens the sleep returns early with
// SleepResult::kAlerted.
SleepResult AlertableSleep(uint64_t ms);

typedef uint32_t TlsHandle;
constexpr TlsHandle kInvalidTlsHandle = UINT_MAX;

TlsHandle AllocateTlsHandle();
bool FreeTlsHandle(TlsHandle handle);
uintptr_t GetTlsValue(TlsHandle handle);
bool SetTlsValue(TlsHandle handle, uintptr_t value);

// Results for a WaitHandle operation.
enum class WaitResult {
  // The state of the specified object is signaled.
  // In a WaitAny the tuple will contain the index of the wait handle that
  // caused the wait to be satisfied.
  kSuccess,
  // The wait was ended by one or more user-mode callbacks queued to the thread.
  // This will occur when is_alertable is set true.
  kUserCallback,
  // The time-out interval elapsed, and the object's state is nonsignaled.
  kTimeout,
  // The function has failed.
  kFailed,
};

// What can be waited for, on libretro/core_waitable.h.
class WaitHandle {
 public:
  WaitHandle(const WaitHandle&) = delete;
  WaitHandle& operator=(const WaitHandle&) = delete;

  xe_waitable* waitable() const { return waitable_; }
  // To end with once it was waited for, or null.
  xe_host_thread* thread() const { return thread_; }

 protected:
  explicit WaitHandle(xe_waitable* waitable, xe_host_thread* thread = nullptr)
      : waitable_(waitable), thread_(thread) {}
  ~WaitHandle() = default;

  xe_waitable* const waitable_;
  xe_host_thread* const thread_;
};

// As a time to wait: until it is over.
constexpr uint64_t kForever = UINT64_MAX;

// Waits until the wait handle is in the signaled state, an alert triggers and
// a user callback is queued to the thread, or the timeout interval elapses.
// If the timeout is zero the call will return immediately instead of waiting
// and if the timeout is kForever the wait will not time out.
WaitResult Wait(WaitHandle* wait_handle, bool is_alertable,
                uint64_t timeout_ms = kForever);

std::pair<WaitResult, size_t> WaitMultiple(WaitHandle* wait_handles[],
                                           size_t wait_handle_count,
                                           bool wait_all, bool is_alertable,
                                           uint64_t timeout_ms = kForever);

// Waits until all of the specified objects are in the signaled state, a
// user callback is queued to the thread, or the time-out interval elapses.
// If the timeout is zero the call will return immediately instead of waiting
// and if the timeout is kForever the wait will not time out.
inline WaitResult WaitAll(WaitHandle* wait_handles[], size_t wait_handle_count,
                          bool is_alertable, uint64_t timeout_ms = kForever) {
  return WaitMultiple(wait_handles, wait_handle_count, true, is_alertable,
                      timeout_ms)
      .first;
}

// Waits until any of the specified objects are in the signaled state, a
// user callback is queued to the thread, or the time-out interval elapses.
// If the timeout is zero the call will return immediately instead of waiting
// and if the timeout is kForever the wait will not time out. The second
// argument of the return tuple indicates which wait handle caused the wait to
// be satisfied or abandoned.
inline std::pair<WaitResult, size_t> WaitAny(WaitHandle* wait_handles[],
                                             size_t wait_handle_count,
                                             bool is_alertable,
                                             uint64_t timeout_ms = kForever) {
  return WaitMultiple(wait_handles, wait_handle_count, false, is_alertable,
                      timeout_ms);
}

// Models a Win32-like event object.
// https://msdn.microsoft.com/en-us/library/windows/desktop/ms682396(v=vs.85).aspx
class Event : public WaitHandle {
 public:
  // One that is not |manual_reset| lets one wait through each time it is set.
  Event(bool manual_reset, bool signaled) : WaitHandle(&event_) {
    Initialize(manual_reset, signaled);
  }

  // Makes it another. Not while it is waited for.
  void Initialize(bool manual_reset, bool signaled) {
    xe_waitable_init_event(&event_, manual_reset, signaled);
  }

  void Set() { xe_waitable_set(&event_); }
  void Reset() { xe_waitable_reset(&event_); }
  // Lets those through that wait now, and is not signaled after.
  void Pulse();

 private:
  xe_waitable event_;
};

// Models a Win32-like semaphore object.
// https://msdn.microsoft.com/en-us/library/windows/desktop/ms682438(v=vs.85).aspx
class Semaphore : public WaitHandle {
 public:
  Semaphore(int count, int most) : WaitHandle(&semaphore_) {
    Initialize(count, most);
  }

  // Makes it another. Not while it is waited for. False, with one that is never
  // signaled, for counts there is none with.
  bool Initialize(int count, int most) {
    const bool valid = most > 0 && count >= 0 && count <= most;
    xe_waitable_init_semaphore(&semaphore_, valid ? uint32_t(count) : 0,
                               valid ? uint32_t(most) : 0);
    return valid;
  }

  // False if that is none, or would be more than the most.
  bool Release(int count, int* out_previous_count) {
    uint32_t before;
    if (count < 1 ||
        !xe_waitable_release(&semaphore_, uint32_t(count), &before)) {
      return false;
    }
    if (out_previous_count) {
      *out_previous_count = int(before);
    }
    return true;
  }

 private:
  xe_waitable semaphore_;
};

struct ThreadPriority {
  static constexpr int32_t kLowest = XE_HOST_THREAD_LOWEST;
  static constexpr int32_t kBelowNormal = XE_HOST_THREAD_BELOW;
  static constexpr int32_t kNormal = XE_HOST_THREAD_NORMAL;
  static constexpr int32_t kAboveNormal = XE_HOST_THREAD_ABOVE;
  static constexpr int32_t kHighest = XE_HOST_THREAD_HIGHEST;
};

// A thread of the core's own, on libretro/core_host_thread.h. Letting go of
// this does not end it.
class Thread final : public WaitHandle {
 public:
  struct CreationParameters {
    size_t stack_size = 4_MiB;
    // It starts with Resume.
    bool create_suspended = false;
  };

  // Creates a thread with the given parameters and calls the start routine from
  // within that thread. Null without memory or a thread.
  static std::unique_ptr<Thread> Create(CreationParameters params,
                                        std::function<void()> start_routine);
  ~Thread() { xe_host_thread_release(thread_); }

  // Ends the calling thread, and does not return. It is one of these.
  static void Exit() { xe_host_thread_exit(); }

  uint32_t system_id() const { return xe_host_thread_id(thread_); }
  // Names the thread for debuggers and the host's own lists.
  void set_name(const std::string& name) {
    xe_host_thread_set_name(thread_, name.c_str());
  }
  // To one of ThreadPriority's.
  void set_priority(int32_t new_priority) {
    xe_host_thread_set_priority(thread_, new_priority);
  }
  // Ends the thread's alertable wait, or its next one, which returns
  // WaitResult::kUserCallback.
  void InterruptAlertableWait() { xe_host_thread_interrupt(thread_); }
  // False if it was started before.
  bool Resume() { return xe_host_thread_let_go(thread_) != 0; }

 private:
  explicit Thread(xe_host_thread* thread)
      : WaitHandle(xe_host_thread_ended(thread), thread) {}
};

// A stackful cooperative fiber: an independent call stack + register context
// that runs on whatever host thread switches into it. Fibers are scheduled
// cooperatively — control only moves between them at explicit SwitchTo()
// calls — which is what lets the guest scheduler serialize guest execution.
//
// Backed by owned libretro-common libco. Unlike Thread, a Fiber is not a host
// wait object; the guest scheduler tracks blocked fibers itself.
class Fiber {
 public:
  struct CreationParameters {
    size_t stack_size = 4_MiB;
  };

  // Creates a suspended fiber that will run |start_routine| the first time it
  // is switched to. The routine runs on the host thread that performs that
  // switch.
  static std::unique_ptr<Fiber> Create(CreationParameters params,
                                       std::function<void()> start_routine);

  // Wraps the calling host thread's current stack as a Fiber so other fibers
  // can switch back to it. Must be called on the thread that will host fibers,
  // before switching away. Establishes the calling context as the current
  // fiber.
  static std::unique_ptr<Fiber> CreateFromThread();

  // Returns the fiber currently executing on this host thread, or nullptr if
  // the thread has not been adopted via CreateFromThread()/a switch.
  static Fiber* GetCurrentFiber();

  // After all dispatch/guest threads have stopped, detach process exception
  // callbacks even if references to retired fiber objects remain.
  static void ShutdownStackHandling();

  // True when |address| lies in a live fiber stack's floor page, meaning the
  // fault is a stack overflow. For crash handlers to label the failure.
  static bool IsStackOverflowFault(const void* address);

  virtual ~Fiber() = default;

  // Switches execution from the current fiber to this one. Returns (on the
  // calling fiber) when some other fiber later switches back to it.
  virtual void SwitchTo() = 0;

  // Marks a fiber whose start routine has returned so teardown does not try to
  // resume it. Switching to a terminated fiber is undefined.
  virtual void SetTerminated() = 0;

  // Runs the start routine again on the same stack, abandoning the frames on
  // it without unwinding them, so nothing they hold is released. Not valid on
  // the current fiber or one adopted by CreateFromThread.
  virtual void Restart() = 0;

  virtual void set_name(std::string name) { name_ = std::move(name); }
  const std::string& name() const { return name_; }

 protected:
  std::string name_;
};

}  // namespace threading
}  // namespace xe

#endif  // XENIA_BASE_THREADING_H_
