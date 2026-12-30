/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/threading.h"

#include "xenia/base/assert.h"
#include "xenia/base/chrono_steady_cast.h"
#include "xenia/base/platform.h"
#include "libretro/core_waitable.h"
#include "xenia/base/threading_timer_queue.h"

#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <ctime>
#include <limits>
#include <memory>

#include <rthreads/retro_eventcount.h>

#if defined(__GLIBCXX__)
#include <cxxabi.h>
#endif

#include "xenia/base/logging.h"

#if XE_PLATFORM_MAC
#include <mach/mach.h>
#include <mach/mach_time.h>
#endif

#if XE_PLATFORM_LINUX
#include <semaphore.h>
#endif

#if defined(__aarch64__) && defined(__linux__)
#include <sys/auxv.h>

#include "xenia/base/cvar.h"
#ifndef HWCAP_EVTSTRM
#define HWCAP_EVTSTRM (1 << 2)
#endif

#endif

#if XE_PLATFORM_LINUX
// SIGEV_THREAD_ID in timer_create(...) is a Linux extension
#define XE_HAS_SIGEV_THREAD_ID 1
#ifdef __GLIBC__
#define sigev_notify_thread_id _sigev_un._tid
#endif
#if __GLIBC__ == 2 && __GLIBC_MINOR__ < 30
#define gettid() syscall(SYS_gettid)
#endif
#else
#define XE_HAS_SIGEV_THREAD_ID 0
#endif

namespace xe {
namespace threading {

template <typename _Rep, typename _Period>
timespec DurationToTimeSpec(std::chrono::duration<_Rep, _Period> duration) {
  auto nanoseconds =
      std::chrono::duration_cast<std::chrono::nanoseconds>(duration);
  auto div = ldiv(nanoseconds.count(), 1000000000L);
  return timespec{div.quot, div.rem};
}

// Thread interruption is done using user-defined signals
// This implementation uses the SIGRTMAX - SIGRTMIN to signal to a thread
// gdb tip, for SIG = SIGRTMIN + SignalType : handle SIG nostop
// lldb tip, for SIG = SIGRTMIN + SignalType : process handle SIG -s false
enum class SignalType {
  kThreadSuspend,
  kThreadUserCallback,
#if XE_PLATFORM_ANDROID
  // pthread_cancel is not available on Android, using a signal handler for
  // simplified PTHREAD_CANCEL_ASYNCHRONOUS-like behavior - not disabling
  // cancellation currently, so should be enough.
  kThreadTerminate,
#endif
  k_Count
};

#if XE_PLATFORM_MAC
// macOS lacks real-time signals (SIGRTMIN/SIGRTMAX). Use SIGUSR1/SIGUSR2.
int GetSystemSignal(SignalType num) {
  switch (num) {
    case SignalType::kThreadSuspend:
      return SIGUSR1;
    case SignalType::kThreadUserCallback:
      return SIGUSR2;
    default:
      assert_always();
      return SIGUSR1;
  }
}

SignalType GetSystemSignalType(int num) {
  switch (num) {
    case SIGUSR1:
      return SignalType::kThreadSuspend;
    case SIGUSR2:
      return SignalType::kThreadUserCallback;
    default:
      assert_always();
      return SignalType::k_Count;
  }
}
#else
int GetSystemSignal(SignalType num) {
  auto result = SIGRTMIN + static_cast<int>(num);
  assert_true(result < SIGRTMAX);
  return result;
}

SignalType GetSystemSignalType(int num) {
  return static_cast<SignalType>(num - SIGRTMIN);
}
#endif

std::array<std::atomic<bool>, static_cast<size_t>(SignalType::k_Count)>
    signal_handler_installed = {};

static void signal_handler(int signal, siginfo_t* info, void* context);

void install_signal_handler(SignalType type) {
  bool expected = false;
  if (!signal_handler_installed[static_cast<size_t>(type)]
           .compare_exchange_strong(expected, true)) {
    return;
  }
  struct sigaction action{};
  action.sa_flags = SA_SIGINFO | SA_RESTART;
  action.sa_sigaction = signal_handler;
  sigemptyset(&action.sa_mask);
  if (sigaction(GetSystemSignal(type), &action, nullptr) != 0) {
    signal_handler_installed[static_cast<size_t>(type)] = false;
  }
}

// TODO(dougvj)
void EnableAffinityConfiguration() {}

// uint64_t ticks() { return mach_absolute_time(); }

uint32_t current_thread_system_id() {
#if XE_PLATFORM_MAC
  return static_cast<uint32_t>(pthread_mach_thread_np(pthread_self()));
#else
  return static_cast<uint32_t>(syscall(SYS_gettid));
#endif
}

void MaybeYield() {
  sched_yield();
  __sync_synchronize();
}

void SyncMemory() { __sync_synchronize(); }

static void SleepFor(timespec rqtp) {
  timespec rmtp = {};
  auto p_rqtp = &rqtp;
  auto p_rmtp = &rmtp;
  int ret = 0;
  do {
    ret = nanosleep(p_rqtp, p_rmtp);
    // Swap requested for remaining in case of signal interruption
    // in which case, we start sleeping again for the remainder
    std::swap(p_rqtp, p_rmtp);
  } while (ret == -1 && errno == EINTR);
}

void Sleep(std::chrono::microseconds duration) {
  SleepFor(DurationToTimeSpec(duration));
}

void NanoSleep(int64_t duration) {
  // Sleep(microseconds) would truncate a sub-microsecond request to zero.
  if (duration <= 0) {
    return;
  }
  SleepFor({static_cast<time_t>(duration / 1000000000LL),
            static_cast<long>(duration % 1000000000LL)});
}

void PreciseSleep(std::chrono::nanoseconds duration) {
  if (duration.count() <= 0) {
    return;
  }
#if defined(__aarch64__) && defined(__linux__)
#endif
  Sleep(std::chrono::duration_cast<std::chrono::microseconds>(duration));
}

void NanoSleepPrecise(int64_t ns) {
#if XE_PLATFORM_MAC
  // Darwin's nanosleep can oversleep by 100-500us under load. Land precisely
  // on the deadline by using mach_wait_until for the bulk of the wait and
  // busy-waiting the last ~200us.
  if (ns <= 0) {
    return;
  }
  static const mach_timebase_info_data_t tb = [] {
    mach_timebase_info_data_t i;
    mach_timebase_info(&i);
    return i;
  }();
  constexpr uint64_t kSpinTailNs = 200'000;
  const uint64_t deadline =
      mach_absolute_time() +
      static_cast<uint64_t>((static_cast<__uint128_t>(ns) * tb.denom) /
                            tb.numer);
  const uint64_t spin_tail = static_cast<uint64_t>(
      (static_cast<__uint128_t>(kSpinTailNs) * tb.denom) / tb.numer);
  if (deadline > mach_absolute_time() + spin_tail) {
    mach_wait_until(deadline - spin_tail);
  }
  while (mach_absolute_time() < deadline) {
  }
#else
  NanoSleep(ns);
#endif
}

// TODO(bwrsandman) Implement by allowing alert interrupts from IO operations
SleepResult AlertableSleep(std::chrono::microseconds duration) {
  Sleep(duration);
  return SleepResult::kSuccess;
}

TlsHandle AllocateTlsHandle() {
  auto key = static_cast<pthread_key_t>(-1);
  auto res = pthread_key_create(&key, nullptr);
  assert_zero(res);
  assert_true(key != static_cast<pthread_key_t>(-1));
  return static_cast<TlsHandle>(key);
}

bool FreeTlsHandle(TlsHandle handle) { return pthread_key_delete(handle) == 0; }

uintptr_t GetTlsValue(TlsHandle handle) {
  return reinterpret_cast<uintptr_t>(pthread_getspecific(handle));
}

bool SetTlsValue(TlsHandle handle, uintptr_t value) {
  return pthread_setspecific(handle, reinterpret_cast<void*>(value)) == 0;
}

// Parked on from the suspend signal handler, so it must stay async-signal-safe.
class SuspendGate {
 public:
  SuspendGate() {
#if !XE_PLATFORM_MAC
    sem_ok_ = sem_init(&sem_, 0, 0) == 0;
#endif
  }
  ~SuspendGate() { Destroy(); }

  SuspendGate(const SuspendGate&) = delete;
  SuspendGate& operator=(const SuspendGate&) = delete;

  // Must run before the signal is raised, never inside the handler.
  bool Arm() {
#if XE_PLATFORM_MAC
    std::lock_guard guard(create_mutex_);
    if (destroyed_) {
      return false;
    }
    if (fds_[0] >= 0) {
      return true;
    }
    if (pipe(fds_) != 0) {
      XELOGE("SuspendGate: pipe() failed: {}", strerror(errno));
      fds_[0] = fds_[1] = -1;
      return false;
    }
    fcntl(fds_[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds_[1], F_SETFD, FD_CLOEXEC);
    // Post() writes under state_mutex_, so the write end must never block.
    fcntl(fds_[1], F_SETFL, fcntl(fds_[1], F_GETFL, 0) | O_NONBLOCK);
    return true;
#else
    return sem_ok_ && !destroyed_;
#endif
  }

  bool Wait() {
#if XE_PLATFORM_MAC
    if (fds_[0] < 0) {
      return false;
    }
    uint8_t token;
    ssize_t n;
    do {
      n = read(fds_[0], &token, 1);  // Flawfinder: ignore
    } while (n < 0 && errno == EINTR);
#else
    if (!sem_ok_) {
      return false;
    }
    int ret;
    do {
      ret = sem_wait(&sem_);
    } while (ret == -1 && errno == EINTR);
#endif
    return true;
  }

  void Post() {
#if XE_PLATFORM_MAC
    if (fds_[1] < 0) {
      return;
    }
    const uint8_t token = 1;
    ssize_t n;
    do {
      n = write(fds_[1], &token, 1);
    } while (n < 0 && errno == EINTR);
    // EAGAIN means a token is already pending, which wakes the gate just as
    // well; WaitSuspended loops on suspend_count_, so an extra one is fine.
#else
    if (sem_ok_) {
      sem_post(&sem_);
    }
#endif
  }

  void Destroy() {
#if XE_PLATFORM_MAC
    std::lock_guard guard(create_mutex_);
    destroyed_ = true;
    if (fds_[0] >= 0) {
      close(fds_[0]);
      fds_[0] = -1;
    }
    if (fds_[1] >= 0) {
      close(fds_[1]);
      fds_[1] = -1;
    }
#else
    if (!destroyed_ && sem_ok_) {
      destroyed_ = true;
      sem_destroy(&sem_);
    }
#endif
  }

 private:
#if XE_PLATFORM_MAC
  int fds_[2] = {-1, -1};
  bool destroyed_ = false;
  std::mutex create_mutex_;
#else
  sem_t sem_;
  bool sem_ok_ = false;
  bool destroyed_ = false;
#endif
};

// Keeps the suspend signal from the calling thread. One that comes meanwhile
// is handled after.
class SuspendSignalBlocked {
 public:
  SuspendSignalBlocked() {
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, GetSystemSignal(SignalType::kThreadSuspend));
    pthread_sigmask(SIG_BLOCK, &signals, &before_);
  }
  ~SuspendSignalBlocked() { pthread_sigmask(SIG_SETMASK, &before_, nullptr); }

 private:
  sigset_t before_;
};

class PosixThread;

// What the wait handles here hand out as their native ones.
struct PosixWaitable {
  xe_waitable waitable;
  bool semaphore = false;  // or an event, which a timer and a thread are too
  // A thread is joined by the first wait that finds it ended.
  PosixThread* thread = nullptr;
};

static PosixWaitable* WaitableOf(const WaitHandle* handle) {
  return static_cast<PosixWaitable*>(handle->native_handle());
}

// -1 for as long as it takes.
static int64_t WaitTime(std::chrono::milliseconds timeout) {
  if (timeout == std::chrono::milliseconds::max()) {
    return -1;
  }
  return std::max<int64_t>(timeout.count(), 0);
}

template <typename T>
class PosixHandle : public T {
 public:
  void* native_handle() const override {
    return const_cast<PosixWaitable*>(&handle_);
  }

 protected:
  PosixWaitable handle_;
};

class PosixThread final : public PosixHandle<Thread> {
 public:
  PosixThread() : PosixThread(pthread_t(), 0) {}
  // For the one thread that was not made here, which runs already.
  explicit PosixThread(pthread_t thread) : PosixThread(thread, kStarted) {
#if XE_PLATFORM_LINUX
    tid_ = static_cast<pid_t>(syscall(SYS_gettid));
#endif
  }
  // FIXME(RodoMa92): a thread that is neither ended nor waited for is left to
  // itself.
  ~PosixThread() override = default;

  bool Initialize(CreationParameters params,
                  std::function<void()> start_routine) {
    if (params.create_suspended) {
      if (!suspend_gate_.Arm()) {
        XELOGE("Thread::Create: could not arm the suspend gate");
        return false;
      }
      state_ = kSuspendedOnce;
    }
    start_routine_ = std::move(start_routine);
    return Start(params);
  }

  void set_name(std::string_view name) override {
    // As much as fits what the host has for it.
    char text[16];
    text[name.copy(text, sizeof(text) - 1)] = 0;
    WaitStarted();
    if (state_.load(std::memory_order_acquire) & kFinished) {
      return;
    }
#if XE_PLATFORM_MAC
    // macOS can only set the current thread's name.
    if (pthread_self() == thread_) {
      pthread_setname_np(text);
    }
#else
    pthread_setname_np(thread_, text);
#endif
  }

  uint32_t system_id() const override {
#if XE_PLATFORM_MAC
    return static_cast<uint32_t>(pthread_mach_thread_np(thread_));
#else
    return static_cast<uint32_t>(thread_);
#endif
  }

  uint64_t affinity_mask() override {
    WaitStarted();
#if XE_PLATFORM_MAC
    // Thread affinity is not supported on macOS.
    return 0;
#else
    cpu_set_t cpu_set;
#if XE_PLATFORM_ANDROID
    if (sched_getaffinity(pthread_gettid_np(thread_), sizeof(cpu_set_t),
                          &cpu_set) != 0) {
      assert_always();
    }
#else
    if (pthread_getaffinity_np(thread_, sizeof(cpu_set_t), &cpu_set) != 0) {
      assert_always();
    }
#endif
    uint64_t result = 0;
    auto cpu_count = std::min(CPU_SETSIZE, 64);
    for (auto i = 0u; i < cpu_count; i++) {
      if (CPU_ISSET(i, &cpu_set)) {
        result |= uint64_t(1) << i;
      }
    }
    return result;
#endif
  }

  void set_affinity_mask(uint64_t mask) override {
    WaitStarted();
#if XE_PLATFORM_MAC
    // Thread affinity is not supported on macOS.
    (void)mask;
    return;
#else
    cpu_set_t cpu_set;
    CPU_ZERO(&cpu_set);
    for (auto i = 0u; i < 64; i++) {
      if (mask & (uint64_t(1) << i)) {
        CPU_SET(i, &cpu_set);
      }
    }
#if XE_PLATFORM_ANDROID
    if (sched_setaffinity(pthread_gettid_np(thread_), sizeof(cpu_set_t),
                          &cpu_set) != 0) {
      assert_always();
    }
#else
    if (pthread_setaffinity_np(thread_, sizeof(cpu_set_t), &cpu_set) != 0) {
      assert_always();
    }
#endif
#endif
  }

  int priority() override {
    WaitStarted();
#if XE_PLATFORM_LINUX
    if (fifo_failed_) {
      // Report nice values mapped back into the SCHED_FIFO 1..32 range so
      // callers see a consistent priority space.
      int nice_val = getpriority(PRIO_PROCESS, tid_);
      return 16 - nice_val;
    }
#endif
    int policy;
    sched_param param{};
    int ret = pthread_getschedparam(thread_, &policy, &param);
    if (ret != 0) {
      return -1;
    }
#if XE_PLATFORM_MAC
    // Reverse the mapping applied in set_priority so callers see xenia-space
    // values 1..32 regardless of Darwin's SCHED_FIFO range (typically 15..47).
    static const int fifo_min = sched_get_priority_min(SCHED_FIFO);
    static const int fifo_max = sched_get_priority_max(SCHED_FIFO);
    const int fifo_range = fifo_max - fifo_min;
    if (fifo_range <= 0) {
      return param.sched_priority;
    }
    return 1 + (param.sched_priority - fifo_min) * 31 / fifo_range;
#else
    return param.sched_priority;
#endif
  }

  void set_priority(int new_priority) override {
    WaitStarted();
#if XE_PLATFORM_LINUX
    if (!fifo_failed_) {
#endif
      sched_param param{};
#if XE_PLATFORM_MAC
      // Xenia's POSIX ThreadPriority tiers are 1/8/16/24/32. Darwin's
      // SCHED_FIFO range is typically 15..47, so linearly remap xenia 1..32
      // into that range to keep all five tiers distinct and monotonically
      // ordered. The guest kernel emulates Xenon quantum decay on its own
      // and re-applies priorities via this path as they change.
      static const int fifo_min = sched_get_priority_min(SCHED_FIFO);
      static const int fifo_max = sched_get_priority_max(SCHED_FIFO);
      param.sched_priority =
          fifo_min + (new_priority - 1) * (fifo_max - fifo_min) / 31;
#else
    param.sched_priority = new_priority;
#endif
      int res = pthread_setschedparam(thread_, SCHED_FIFO, &param);
      if (res == 0) {
        return;
      }
#if XE_PLATFORM_LINUX
      // SCHED_FIFO requires CAP_SYS_NICE or root on Linux; fall back to
      // nice values under SCHED_OTHER for unprivileged runs.
      if (res == EPERM) {
        fifo_failed_ = true;
      } else {
        XELOGW("Unexpected error {} while setting SCHED_FIFO priority", res);
        fifo_failed_ = true;
      }
    }
    // Map SCHED_FIFO range (1..32) to nice range (19..-19), fifo 16 → nice 0.
    int nice_val = 16 - new_priority;
    if (nice_val < -20) {
      nice_val = -20;
    }
    if (nice_val > 19) {
      nice_val = 19;
    }
    if (tid_ > 0) {
      setpriority(PRIO_PROCESS, tid_, nice_val);
    }
#else
    XELOGW("pthread_setschedparam failed: err={} '{}'", res,
           std::strerror(res));
#endif
  }

  void InterruptAlertableWait() override {
    WaitStarted();
#if XE_PLATFORM_MAC
    // No pthread_sigqueue on macOS, use pthread_kill (no si_value payload).
    pthread_kill(thread_, GetSystemSignal(SignalType::kThreadUserCallback));
#elif XE_PLATFORM_ANDROID
    sigval value{};
    value.sival_ptr = this;
    sigqueue(pthread_gettid_np(thread_),
             GetSystemSignal(SignalType::kThreadUserCallback), value);
#else
    sigval value{};
    value.sival_ptr = this;
    pthread_sigqueue(thread_, GetSystemSignal(SignalType::kThreadUserCallback),
                     value);
#endif
  }

  bool Resume(uint32_t* out_previous_suspend_count) override {
    WaitStarted();
    uint32_t state = state_.load(std::memory_order_acquire);
    do {
      if (out_previous_suspend_count) {
        *out_previous_suspend_count = 0;
      }
      if ((state & kFinished) || state < kSuspendedOnce) {
        return false;
      }
    } while (!state_.compare_exchange_weak(state, state - kSuspendedOnce));
    if (out_previous_suspend_count) {
      *out_previous_suspend_count = state / kSuspendedOnce;
    }
    if (state / kSuspendedOnce == 1) {
      suspend_gate_.Post();
    }
    return true;
  }

  bool Suspend(uint32_t* out_previous_suspend_count) override {
    if (out_previous_suspend_count) {
      *out_previous_suspend_count = 0;
    }
    WaitStarted();
    if (!suspend_gate_.Arm()) {
      return false;
    }
    uint32_t state = state_.load(std::memory_order_acquire);
    do {
      if (state & kFinished) {
        return false;
      }
    } while (!state_.compare_exchange_weak(state, state + kSuspendedOnce));
    if (out_previous_suspend_count) {
      *out_previous_suspend_count = state / kSuspendedOnce;
    }
    // One that is suspended already is told nothing more: a second signal
    // would nest its handler, and Resume wakes it once, when the count is 0.
    if (state >= kSuspendedOnce) {
      return true;
    }
    if (pthread_self() == thread_) {
      // No signal to oneself either.
      SuspendSignalBlocked blocked;
      WaitSuspended();
      return true;
    }
    return pthread_kill(thread_, GetSystemSignal(SignalType::kThreadSuspend)) ==
           0;
  }

  void Terminate(int exit_code) override {
    const bool is_current_thread = pthread_self() == thread_;
    if (state_.fetch_or(kFinished) & kFinished) {
      if (is_current_thread) {
        // The other thread's pthread_cancel may never arrive; exit here.
        XELOGW("Terminate: thread was already marked finished; exiting");
#if XE_PLATFORM_MAC && defined(__aarch64__)
        pthread_jit_write_protect_np(1);
#endif
        pthread_exit(nullptr);
      }
      return;
    }
    // Whoever waits for it may free this object from here on.
    const pthread_t thread = thread_;
    xe_waitable_set(&handle_.waitable);
    if (is_current_thread) {
#if XE_PLATFORM_MAC && defined(__aarch64__)
      pthread_jit_write_protect_np(1);
#endif
      pthread_exit(reinterpret_cast<void*>(intptr_t(exit_code)));
    }
#if XE_PLATFORM_ANDROID
    if (pthread_kill(thread, GetSystemSignal(SignalType::kThreadTerminate)) !=
        0) {
      assert_always();
    }
#else
    if (pthread_cancel(thread) != 0) {
      assert_always();
    }
    // It ends where it goes to sleep, which one that sleeps has behind it.
    xe_waitables_wake_all();
#endif
  }

  /// Runs in the signal handler: only SuspendGate may block here. Elsewhere it
  /// is for a thread that has the signal blocked: the handler would take what
  /// Resume leaves at the gate, and the wait under it would not end.
  void WaitSuspended() {
    // SIGUSR1 does not queue, so a spare token is possible: re-check the count.
    while (state_.load(std::memory_order_acquire) >= kSuspendedOnce) {
      if (!suspend_gate_.Wait()) {
        struct timespec ts = {0, 1000 * 1000};
        nanosleep(&ts, nullptr);
      }
    }
  }

  // After a wait that found it ended.
  void Join() {
    // Terminate() signals before the thread is gone.
    if (thread_ && !joined_.exchange(true)) {
      pthread_join(thread_, nullptr);
      suspend_gate_.Destroy();
    }
  }

 private:
  // state_: two flags, and how many times it is suspended above them.
  static constexpr uint32_t kStarted = 1;
  static constexpr uint32_t kFinished = 2;
  static constexpr uint32_t kSuspendedOnce = 4;

  PosixThread(pthread_t thread, uint32_t state)
      : thread_(thread), state_(state) {
    handle_.thread = this;
    xe_waitable_init_event(&handle_.waitable, true, false);
    xe_waitable_init_event(&started_, true, false);
  }

  bool Start(const CreationParameters& params) {
    auto attempt_create = [&](size_t stack_size, bool use_custom_stack_size) {
      pthread_attr_t attr;
      int result = pthread_attr_init(&attr);
      if (result != 0) {
        return result;
      }

      if (use_custom_stack_size) {
        result = pthread_attr_setstacksize(&attr, stack_size);
        if (result != 0) {
          pthread_attr_destroy(&attr);
          return result;
        }
      }

      if (params.initial_priority != 0) {
        sched_param sched{};
#if XE_PLATFORM_MAC
        // Remap into Darwin's SCHED_FIFO range (see set_priority).
        static const int fifo_min = sched_get_priority_min(SCHED_FIFO);
        static const int fifo_max = sched_get_priority_max(SCHED_FIFO);
        sched.sched_priority = fifo_min + (params.initial_priority - 1) *
                                              (fifo_max - fifo_min) / 31;
#else
        sched.sched_priority = params.initial_priority + 1;
#endif
        result = pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
        if (result != 0) {
          pthread_attr_destroy(&attr);
          return result;
        }
        result = pthread_attr_setschedparam(&attr, &sched);
        if (result != 0) {
          pthread_attr_destroy(&attr);
          return result;
        }
      }

      result = pthread_create(&thread_, &attr, ThreadStartRoutine, this);
      pthread_attr_destroy(&attr);
      return result;
    };

    int result = attempt_create(params.stack_size, true);
    if (result == 0) {
      return true;
    }

#if XE_PLATFORM_IOS
    XELOGW(
        "pthread_create failed (stack=0x{:X}, err={} '{}'); "
        "retrying with smaller stack",
        static_cast<uint32_t>(params.stack_size), result,
        std::strerror(result));
    // iOS can fail thread creation under memory pressure if requested stack
    // size is too large. Retry with progressively smaller stacks before giving
    // up.
    size_t retry_stack_size = params.stack_size / 2;
    constexpr size_t kMinRetryStackSize = size_t(1) * 1024 * 1024;
    while (retry_stack_size >= kMinRetryStackSize) {
      result = attempt_create(retry_stack_size, true);
      if (result == 0) {
        XELOGW("pthread_create succeeded with fallback stack size 0x{:X}",
               static_cast<uint32_t>(retry_stack_size));
        return true;
      }
      retry_stack_size /= 2;
    }

    // Final attempt using platform default stack size.
    result = attempt_create(0, false);
    if (result == 0) {
      XELOGW(
          "pthread_create succeeded using platform default stack size after "
          "fallback retries");
      return true;
    }
#endif

    XELOGE("pthread_create failed (stack=0x{:X}, err={} '{}')",
           static_cast<uint32_t>(params.stack_size), result,
           std::strerror(result));
    return false;
  }

  void WaitStarted() {
    if (!(state_.load(std::memory_order_acquire) & kStarted)) {
      xe_waitable_wait(&started_, -1);
    }
  }

  static void* ThreadStartRoutine(void* parameter);

  pthread_t thread_;
#if XE_PLATFORM_LINUX
  pid_t tid_ = 0;             // Kernel TID for setpriority() fallback.
  bool fifo_failed_ = false;  // True after SCHED_FIFO was rejected.
#endif
  std::atomic<uint32_t> state_;  // the signal handler reads it too
  std::atomic<bool> joined_{false};
  SuspendGate suspend_gate_;
  xe_waitable started_;
  std::function<void()> start_routine_;
};

static WaitResult ResultOf(int result) {
  switch (result) {
    case XE_WAIT_DONE:
      return WaitResult::kSuccess;
    case XE_WAIT_TIMEOUT:
      return WaitResult::kTimeout;
    default:
      return WaitResult::kFailed;
  }
}

static void AfterWait(PosixWaitable* handle) {
  if (handle->thread) {
    handle->thread->Join();
  }
}

WaitResult Wait(WaitHandle* wait_handle, bool is_alertable,
                std::chrono::milliseconds timeout) {
  if (!wait_handle) {
    return WaitResult::kFailed;
  }
  PosixWaitable* handle = WaitableOf(wait_handle);
  const int result = xe_waitable_wait(&handle->waitable, WaitTime(timeout));
  if (result == XE_WAIT_DONE) {
    AfterWait(handle);
  }
  return ResultOf(result);
}

WaitResult SignalAndWait(WaitHandle* wait_handle_to_signal,
                         WaitHandle* wait_handle_to_wait_on, bool is_alertable,
                         std::chrono::milliseconds timeout) {
  if (!wait_handle_to_signal || !wait_handle_to_wait_on) {
    return WaitResult::kFailed;
  }
  PosixWaitable* signal = WaitableOf(wait_handle_to_signal);
  if (signal->semaphore) {
    if (!xe_waitable_release(&signal->waitable, 1, nullptr)) {
      return WaitResult::kFailed;
    }
  } else if (!signal->thread) {
    xe_waitable_set(&signal->waitable);
  }
  return Wait(wait_handle_to_wait_on, is_alertable, timeout);
}

std::pair<WaitResult, size_t> WaitMultiple(WaitHandle* wait_handles[],
                                           size_t wait_handle_count,
                                           bool wait_all, bool is_alertable,
                                           std::chrono::milliseconds timeout) {
  if (!wait_handle_count || wait_handle_count > XE_WAITABLE_MOST) {
    return std::make_pair(WaitResult::kFailed, size_t(0));
  }
  xe_waitable* list[XE_WAITABLE_MOST];
  for (size_t i = 0; i < wait_handle_count; ++i) {
    if (!wait_handles[i]) {
      return std::make_pair(WaitResult::kFailed, size_t(0));
    }
    list[i] = &WaitableOf(wait_handles[i])->waitable;
  }
  unsigned index;
  const int result = xe_waitable_wait_many(list, unsigned(wait_handle_count),
                                           wait_all, WaitTime(timeout), &index);
  if (result == XE_WAIT_DONE) {
    for (size_t i = wait_all ? 0 : index;
         i < (wait_all ? wait_handle_count : index + 1); ++i) {
      AfterWait(WaitableOf(wait_handles[i]));
    }
  }
  return std::make_pair(ResultOf(result), size_t(index));
}

class PosixEvent final : public PosixHandle<Event> {
 public:
  PosixEvent(bool manual_reset, bool initial_state) {
    xe_waitable_init_event(&handle_.waitable, manual_reset, initial_state);
  }
  void Set() override { xe_waitable_set(&handle_.waitable); }
  void Reset() override { xe_waitable_reset(&handle_.waitable); }
  EventInfo Query() override {
    EventInfo result{};
    assert_always();
    return result;
  }
  void Pulse() override {
    using namespace std::chrono_literals;
    Set();
    MaybeYield();
    Sleep(10us);
    Reset();
  }
};

std::unique_ptr<Event> Event::CreateManualResetEvent(bool initial_state) {
  return std::make_unique<PosixEvent>(true, initial_state);
}

std::unique_ptr<Event> Event::CreateAutoResetEvent(bool initial_state) {
  return std::make_unique<PosixEvent>(false, initial_state);
}

class PosixSemaphore final : public PosixHandle<Semaphore> {
 public:
  PosixSemaphore(int initial_count, int maximum_count) {
    handle_.semaphore = true;
    xe_waitable_init_semaphore(&handle_.waitable, uint32_t(initial_count),
                               uint32_t(maximum_count));
  }
  bool Release(int release_count, int* out_previous_count) override {
    uint32_t before;
    if (release_count < 1 ||
        !xe_waitable_release(&handle_.waitable, uint32_t(release_count),
                             &before)) {
      return false;
    }
    if (out_previous_count) {
      *out_previous_count = int(before);
    }
    return true;
  }
};

std::unique_ptr<Semaphore> Semaphore::Create(int initial_count,
                                             int maximum_count) {
  if (initial_count < 0 || initial_count > maximum_count ||
      maximum_count <= 0) {
    return nullptr;
  }
  return std::make_unique<PosixSemaphore>(initial_count, maximum_count);
}

// Set and Cancel are for one thread at a time. The timer queue's calls are
// over when Disarm returns, so they never meet either.
class PosixTimer final : public PosixHandle<Timer> {
 public:
  explicit PosixTimer(bool manual_reset) {
    xe_waitable_init_event(&handle_.waitable, manual_reset, false);
  }
  ~PosixTimer() override { timer_.Disarm(); }

  bool Set(WClock_::time_point due_time, std::chrono::milliseconds period,
           TimerCallback callback, void* userdata) override {
    timer_.Disarm();
    callback_ = callback;
    userdata_ = userdata;
    xe_waitable_reset(&handle_.waitable);
    timer_ = QueueTimerRecurring(
        &Expired, this, date::clock_cast<TimerClock>(due_time), period);
    return bool(timer_);
  }
  bool Cancel() override {
    timer_.Disarm();
    return true;
  }

 private:
  static void Expired(void* userdata) {
    auto timer = static_cast<PosixTimer*>(userdata);
    // The callback may set the timer again.
    TimerCallback callback = timer->callback_;
    void* callback_userdata = timer->userdata_;
    xe_waitable_set(&timer->handle_.waitable);
    if (callback) {
      callback(callback_userdata);
    }
  }

  TimerRef timer_;
  TimerCallback callback_ = nullptr;
  void* userdata_ = nullptr;
};

std::unique_ptr<Timer> Timer::CreateManualResetTimer() {
  return std::make_unique<PosixTimer>(true);
}

std::unique_ptr<Timer> Timer::CreateSynchronizationTimer() {
  return std::make_unique<PosixTimer>(false);
}

// Signal handlers must be able to run when a fiber stack is exhausted, so every
// thread has a stack for them, which the host forgets before it is freed.
class SignalStack {
 public:
  SignalStack() : memory_(new uint8_t[kSize]) {
    stack_t stack = {};
    stack.ss_sp = memory_.get();
    stack.ss_size = kSize;
    sigaltstack(&stack, &before_);
  }
  ~SignalStack() { sigaltstack(&before_, nullptr); }

 private:
  static constexpr size_t kSize = 64 * 1024;
  std::unique_ptr<uint8_t[]> memory_;
  stack_t before_ = {};
};

thread_local PosixThread* current_thread_ = nullptr;

void* PosixThread::ThreadStartRoutine(void* parameter) {
#if !XE_PLATFORM_ANDROID
  // Deferred so cancellation unwinds only at safe points, never mid-malloc.
  if (pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr) != 0) {
    assert_always();
  }
#endif
  threading::set_name("");

  SignalStack signal_stack;

  auto thread = static_cast<PosixThread*>(parameter);
  // It goes with the thread, not with the object.
  auto start_routine = std::move(thread->start_routine_);

  current_thread_ = thread;
#if XE_PLATFORM_LINUX
  thread->tid_ = static_cast<pid_t>(syscall(SYS_gettid));
#endif
  {
    // From here on it can be suspended.
    SuspendSignalBlocked blocked;
    thread->state_.fetch_or(kStarted);
    xe_waitable_set(&thread->started_);
    // Returns at once when it was not made suspended or is resumed by now.
    thread->WaitSuspended();
  }

  try {
    start_routine();
  }
#if defined(__GLIBCXX__)
  // pthread_exit/cancel sentinel; must propagate.
  catch (abi::__forced_unwind&) {
    throw;
  }
#endif
  catch (const std::exception& e) {
    XELOGE("Host thread terminated by uncaught exception: {}", e.what());
  } catch (...) {
    XELOGE("Host thread terminated by unknown exception");
  }

  retro_eventcount_thread_cleanup();
  current_thread_ = nullptr;
  thread->state_.fetch_or(kFinished);
  // Whoever waits for it may free the object from here on.
  xe_waitable_set(&thread->handle_.waitable);
  return nullptr;
}

std::unique_ptr<Thread> Thread::Create(CreationParameters params,
                                       std::function<void()> start_routine) {
  install_signal_handler(SignalType::kThreadSuspend);
  install_signal_handler(SignalType::kThreadUserCallback);
#if XE_PLATFORM_ANDROID
  install_signal_handler(SignalType::kThreadTerminate);
#endif
  auto thread = std::make_unique<PosixThread>();
  if (!thread->Initialize(params, std::move(start_routine))) {
    return nullptr;
  }
  assert_not_null(thread);
  return thread;
}

Thread* Thread::GetCurrentThread() {
  if (current_thread_) {
    return current_thread_;
  }

  // Should take this route only for threads not created by Thread::Create.
  // The only thread not created by Thread::Create should be the main thread.
  pthread_t handle = pthread_self();

  current_thread_ = new PosixThread(handle);
  // TODO(bwrsandman): Disabling deleting thread_local current thread to prevent
  //                   assert in destructor. Since this is thread local, the
  //                   "memory leaking" is controlled.
  // atexit([] { delete current_thread_; });

  return current_thread_;
}

void Thread::Exit(int exit_code) {
  if (current_thread_) {
    current_thread_->Terminate(exit_code);
  } else {
    // Should only happen with the main thread
#if XE_PLATFORM_MAC && defined(__aarch64__)
    pthread_jit_write_protect_np(1);
#endif
    pthread_exit(reinterpret_cast<void*>(exit_code));
  }
  // Function must not return
  assert_always();
}

void set_name(const std::string_view name) {
#if XE_PLATFORM_MAC
  pthread_setname_np(std::string(name).c_str());
#else
  pthread_setname_np(pthread_self(), std::string(name).c_str());
#endif
}

static void signal_handler(int signal, siginfo_t* info, void* /*context*/) {
  switch (GetSystemSignalType(signal)) {
    case SignalType::kThreadSuspend: {
      if (!current_thread_) {
        // current_thread_ is NULL - this can happen if the signal arrives
        // before the thread has initialized or after it has exited.
        return;
      }
      current_thread_->WaitSuspended();
    } break;
    case SignalType::kThreadUserCallback:
      // That it came is all there is to it.
      break;
#if XE_PLATFORM_ANDROID
    case SignalType::kThreadTerminate: {
      pthread_exit(reinterpret_cast<void*>(-1));
    } break;
#endif
    default:
      assert_always();
  }
}

}  // namespace threading
}  // namespace xe
