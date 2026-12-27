/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <mutex>
#include <new>

#include "xenia/base/assert.h"
#include "xenia/base/platform.h"
#include "xenia/base/threading.h"
#include "xenia/base/threading_timer_queue.h"
#include "libretro/core_pause_gate.h"
#include "libretro/core_timer_heap.h"
#include "libretro/core_mpsc_records.h"
#include <rthreads/rthreads.h>
#include <rthreads/retro_eventcount.h>

#if XE_PLATFORM_WIN32
#include "xenia/base/platform_win.h"
#endif


namespace xe {
namespace threading {

using WaitItem = TimerQueueWaitItem;
class TimerQueue {
 public:
  using clock = WaitItem::clock;
  static_assert(clock::is_steady);

 public:
  TimerQueue()
      : records_(xe_mpsc_records_new(kWaitCount), xe_mpsc_records_free), shutdown_(0) {
    if (!records_) throw std::bad_alloc();
    pause_gate_.reset(xe_pause_gate_new());
    if (!pause_gate_ || !retro_eventcount_init(&changed_)) throw std::bad_alloc();
#if XE_PLATFORM_WIN32
    wake_event_ = CreateEventW(nullptr, false, false, nullptr);
    if (!wake_event_) {
      retro_eventcount_free(&changed_);
      throw std::bad_alloc();
    }
    wait_timer_ = CreateWaitableTimerExW(nullptr, nullptr,
                                         CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                         TIMER_ALL_ACCESS);
    if (!wait_timer_) {
      // Before Windows 10 1803.
      wait_timer_ =
          CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }
#endif
    dispatch_thread_ = sthread_create([](void* context) {
      static_cast<TimerQueue*>(context)->TimerThreadMain();
    }, this);
    if (!dispatch_thread_) {
#if XE_PLATFORM_WIN32
      if (wait_timer_) CloseHandle(wait_timer_);
      CloseHandle(wake_event_);
#endif
      retro_eventcount_free(&changed_);
      throw std::bad_alloc();
    }
  }

  ~TimerQueue() {
    retro_atomic_store_release_int(&shutdown_, 1);
    xe_mpsc_records_stop(records_.get());
    xe_pause_gate_stop(pause_gate_.get());
    Wake();
    sthread_join(dispatch_thread_);
    dispatch_thread_ = nullptr;
    // A retained weak item's final owner may outlive queue shutdown. Its
    // terminal state must be visible before the parent queue is destroyed.
    for (uint32_t i = 0; i < waiting_.count; ++i) {
      Drop(static_cast<WaitItem*>(waiting_.entries[i].item));
    }
    xe_timer_heap_free(&waiting_);
    for (WaitItem* item : buffer_) {
      if (item) Drop(item);
    }
    retro_eventcount_notify(&changed_);
#if XE_PLATFORM_WIN32
    CloseHandle(wait_timer_);
    CloseHandle(wake_event_);
#endif
    retro_eventcount_free(&changed_);
  }

  void TimerThreadMain() {
    size_t next_sequence = 0;
    xe::threading::set_name("xe::threading::TimerQueue");

    while (!retro_atomic_load_acquire_int(&shutdown_)) {
      if (!xe_pause_gate_wait_index(pause_gate_.get(), 0)) break;
      {
        // Consume new wait items and add them to sorted wait queue
        size_t available = WaitUntilPublished(
            next_sequence,
            waiting_.count
                ? static_cast<WaitItem*>(waiting_.entries[0].item)->due_
                : clock::now() + kIdleWait);

        // Check for timeout
        if (available != next_sequence - 1) {
          do {
            WaitItem*& published = buffer_[next_sequence & (kWaitCount - 1)];
            Keep(published);
            published = nullptr;
            xe_mpsc_records_advance(records_.get(), 1);
            ++next_sequence;
          } while (xe_mpsc_records_peek(records_.get(), nullptr));

          xe_mpsc_records_commit(records_.get());
        }
      }

      if (retro_atomic_load_relaxed_int(&cancelled_) &&
          retro_atomic_exchange_int(&cancelled_, 0)) {
        xe_timer_heap_sweep(&waiting_, [](void* item) {
          auto* wait_item = static_cast<WaitItem*>(item);
          if (retro_atomic_load_acquire_int(&wait_item->state_) !=
              static_cast<int>(WaitItem::State::kDisarmed)) {
            return false;
          }
          Drop(wait_item);
          return true;
        });
      }
      if (xe_pause_gate_is_paused(pause_gate_.get()) ||
          retro_atomic_load_acquire_int(&shutdown_)) continue;

      {
        // Check wait queue, invoke callbacks and reschedule
        // Those that go on wait here, so that each that is due has its turn.
        WaitItem* again = nullptr;
        WaitItem** again_end = &again;
        while (waiting_.count && !xe_pause_gate_is_paused(pause_gate_.get()) &&
               !retro_atomic_load_acquire_int(&shutdown_) &&
               static_cast<WaitItem*>(waiting_.entries[0].item)->due_ <=
                   clock::now()) {
          auto* wait_item =
              static_cast<WaitItem*>(xe_timer_heap_pop(&waiting_));

          // Ensure that it isn't disarmed
          if (retro_atomic_cas_int(&wait_item->state_, static_cast<int>(WaitItem::State::kIdle),
                                   static_cast<int>(WaitItem::State::kInCallback))) {
            // Possibility to dispatch to a thread pool here
            assert_not_null(wait_item->callback_);
            wait_item->callback_(wait_item->userdata_);

            if (wait_item->interval_ != clock::duration::zero() &&
                retro_atomic_load_acquire_int(&wait_item->state_) !=
                    static_cast<int>(WaitItem::State::kInCallbackSelfDisarmed)) {
              // Item is recurring and didn't self-disarm during callback:
              wait_item->due_ += wait_item->interval_;
              retro_atomic_store_release_int(&wait_item->state_, static_cast<int>(WaitItem::State::kIdle));
              wait_item->next_ = nullptr;
              *again_end = wait_item;
              again_end = &wait_item->next_;
            } else {
              Drop(wait_item);
            }
          } else {
            // Specifically, kInCallback is illegal here
            assert_true(static_cast<int>(WaitItem::State::kDisarmed) == retro_atomic_load_acquire_int(&wait_item->state_));
            Drop(wait_item);
          }
          retro_eventcount_notify(&changed_);
        }
        while (again) {
          WaitItem* const wait_item = again;
          again = wait_item->next_;
          Keep(wait_item);
        }
      }
    }
  }

  std::shared_ptr<WaitItem> QueueTimer(std::shared_ptr<WaitItem> wait_item) {
    // Mitigate callback flooding
    wait_item->due_ =
        std::max(clock::now() - wait_item->interval_, wait_item->due_);

    size_t sequence;
    if (!xe_mpsc_records_claim(records_.get(), 1, &sequence)) {
      retro_atomic_store_release_int(&wait_item->state_, static_cast<int>(WaitItem::State::kDisarmed));
      return wait_item;
    }
    wait_item->queued_ = wait_item;
    buffer_[sequence & (kWaitCount - 1)] = wait_item.get();
    xe_mpsc_records_publish(records_.get(), sequence, 1);
    Wake();

    return wait_item;
  }

  bool IsDispatchThread() const { return dispatch_thread_ && sthread_isself(dispatch_thread_); }
  void Wake() {
    retro_eventcount_notify(&changed_);
#if XE_PLATFORM_WIN32
    if (!IsDispatchThread()) SetEvent(wake_event_);
#endif
  }
  void Cancelled() {
    retro_atomic_store_release_int(&cancelled_, 1);
    Wake();
  }
  void WaitForCallback(WaitItem* item) {
    const int key = retro_eventcount_prepare_wait(&changed_);
    const int state = retro_atomic_load_acquire_int(&item->state_);
    if (state == static_cast<int>(WaitItem::State::kInCallback) ||
        state == static_cast<int>(WaitItem::State::kInCallbackSelfDisarmed))
      retro_eventcount_commit_wait(&changed_, key);
    else retro_eventcount_cancel_wait(&changed_);
  }
  bool PauseForState(int64_t timeout_us) {
    if (IsDispatchThread()) return false;
    xe_pause_gate_set(pause_gate_.get(), 1);
    Wake();
    if (xe_pause_gate_wait_workers(pause_gate_.get(), 1, timeout_us)) return true;
    ResumeFromState();
    return false;
  }
  void ResumeFromState() { xe_pause_gate_set(pause_gate_.get(), 0); Wake(); }

 private:
  // Ends one the queue had, which may be the end of it.
  static void Drop(WaitItem* item) {
    const std::shared_ptr<WaitItem> queued = std::move(item->queued_);
    retro_atomic_store_release_int(
        &item->state_, static_cast<int>(WaitItem::State::kDisarmed));
  }
  void Keep(WaitItem* item) {
    if (!xe_timer_heap_push(&waiting_, item->due_.time_since_epoch().count(),
                            item)) {
      Drop(item);
    }
  }

  // Returns the last published sequence, or next_sequence - 1 if nothing new
  // was published.
  size_t WaitUntilPublished(size_t next_sequence,
                                    clock::time_point timeout) {
#if XE_PLATFORM_WIN32
    size_t available =
        (xe_mpsc_records_peek(records_.get(), nullptr) ? next_sequence : next_sequence - 1);
    if (available != next_sequence - 1 || xe_pause_gate_is_paused(pause_gate_.get()) ||
        retro_atomic_load_acquire_int(&cancelled_) || retro_atomic_load_acquire_int(&shutdown_)) {
      return available;
    }
    auto wait = timeout - clock::now();
    if (wait <= clock::duration::zero()) {
      return available;
    }
    // A negative due time is relative, in 100 ns units.
    LARGE_INTEGER due_time;
    due_time.QuadPart =
        -std::chrono::ceil<
             std::chrono::duration<int64_t, std::ratio<1, 10000000>>>(wait)
             .count();
    HANDLE handles[] = {wake_event_, wait_timer_};
    DWORD handle_count = 1;
    if (wait_timer_ &&
        SetWaitableTimer(wait_timer_, &due_time, 0, nullptr, nullptr, false)) {
      handle_count = 2;
    }
    WaitForMultipleObjects(
        handle_count, handles, false,
        handle_count == 2
            ? INFINITE
            : DWORD(
                  std::chrono::ceil<std::chrono::milliseconds>(wait).count()));
    // A publish from another thread sets the event once it is visible. This
    // thread's own publishes came before the check above.
    return (xe_mpsc_records_peek(records_.get(), nullptr) ? next_sequence : next_sequence - 1);
#else
    for (;;) {
      const int key = retro_eventcount_prepare_wait(&changed_);
      size_t available = (xe_mpsc_records_peek(records_.get(), nullptr) ? next_sequence : next_sequence - 1);
      const auto remaining = std::chrono::ceil<std::chrono::microseconds>(timeout - clock::now()).count();
      if (available != next_sequence - 1 || remaining <= 0 ||
          xe_pause_gate_is_paused(pause_gate_.get()) ||
          retro_atomic_load_acquire_int(&cancelled_) || retro_atomic_load_acquire_int(&shutdown_)) {
        retro_eventcount_cancel_wait(&changed_);
        return available;
      }
      retro_eventcount_commit_wait_timeout(&changed_, key, remaining);
    }
#endif
  }

  static constexpr clock::duration kIdleWait = std::chrono::seconds(60);

  // This ring buffer will be used to introduce timers queued by the public API
  static constexpr size_t kWaitCount = 512;
  WaitItem* buffer_[kWaitCount] = {};
  std::unique_ptr<xe_mpsc_records, decltype(&xe_mpsc_records_free)> records_;

  // The active timers, by due_, of the dedicated thread.
  xe_timer_heap waiting_ = {};
  retro_atomic_int_t shutdown_, cancelled_ = 0;
  sthread_t* dispatch_thread_ = nullptr;
  retro_eventcount_t changed_;
  std::unique_ptr<xe_pause_gate, decltype(&xe_pause_gate_free)> pause_gate_{nullptr, xe_pause_gate_free};
#if XE_PLATFORM_WIN32
  // Set after a publish from another thread.
  HANDLE wake_event_ = nullptr;
  HANDLE wait_timer_ = nullptr;
#endif
};

// No worker may start under the Windows DLL loader lock.
static std::mutex timer_queue_mutex_;
static std::unique_ptr<TimerQueue> timer_queue_;
static retro_atomic_ptr_t published_timer_queue_ = nullptr;

static TimerQueue& GetTimerQueue() {
  if (auto* ready = static_cast<TimerQueue*>(retro_atomic_load_acquire_ptr(&published_timer_queue_)))
    return *ready;
  std::lock_guard<std::mutex> lock(timer_queue_mutex_);
  if (!timer_queue_) timer_queue_ = std::make_unique<TimerQueue>();
  retro_atomic_store_release_ptr(&published_timer_queue_, timer_queue_.get());
  return *timer_queue_;
}

void ShutdownTimerQueue() {
  std::unique_ptr<TimerQueue> stopped;
  {
    std::lock_guard<std::mutex> lock(timer_queue_mutex_);
    retro_atomic_store_release_ptr(&published_timer_queue_, nullptr);
    stopped = std::move(timer_queue_);
  }
  // Destruction uses the queue's existing wake-and-join sequence outside the
  // manager lock, so an in-flight callback can finish.
}

bool PauseTimerQueueForState(int64_t timeout_us) {
  auto* queue = static_cast<TimerQueue*>(retro_atomic_load_acquire_ptr(&published_timer_queue_));
  return !queue || queue->PauseForState(timeout_us);
}
void ResumeTimerQueueFromState() {
  auto* queue = static_cast<TimerQueue*>(retro_atomic_load_acquire_ptr(&published_timer_queue_));
  if (queue) queue->ResumeFromState();
}

void TimerQueueWaitItem::Disarm() {
  int state;
  if (retro_atomic_load_acquire_int(&state_) == static_cast<int>(State::kDisarmed)) return;
  if (parent_queue_->IsDispatchThread()) {
    state = retro_atomic_load_acquire_int(&state_);
    if (state == static_cast<int>(State::kInCallbackSelfDisarmed)) return;
    if (retro_atomic_cas_int(&state_, static_cast<int>(State::kInCallback),
                              static_cast<int>(State::kInCallbackSelfDisarmed))) return;
  }
  for (;;) {
    state = retro_atomic_load_acquire_int(&state_);
    if (state == static_cast<int>(State::kDisarmed)) return;
    if (state == static_cast<int>(State::kIdle) &&
        retro_atomic_cas_int(&state_, state, static_cast<int>(State::kDisarmed))) {
      parent_queue_->Cancelled();
      return;
    }
    // No sleep/backoff polling: the completion publication wakes waiters.
    parent_queue_->WaitForCallback(this);
  }
}
std::shared_ptr<WaitItem> QueueTimerOnce(WaitItem::Callback callback,
                                         void* userdata,
                                         WaitItem::clock::time_point due) {
  TimerQueue& queue = GetTimerQueue();
  return queue.QueueTimer(std::make_shared<WaitItem>(
      callback, userdata, &queue, due, WaitItem::clock::duration::zero()));
}
std::shared_ptr<WaitItem> QueueTimerRecurring(
    WaitItem::Callback callback, void* userdata,
    WaitItem::clock::time_point due, WaitItem::clock::duration interval) {
  TimerQueue& queue = GetTimerQueue();
  return queue.QueueTimer(
      std::make_shared<WaitItem>(callback, userdata, &queue, due, interval));
}

}  // namespace threading
}  // namespace xe
