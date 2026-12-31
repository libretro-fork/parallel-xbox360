#include "core_timer_queue.h"

#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <queues/mpsc_stack.h>
#include <retro_atomic.h>
#include <rthreads/retro_eventcount.h>
#include <rthreads/rthreads.h>

#include "core_pause_gate.h"
#include "core_pointer_pool.h"
#include "core_timer_heap.h"

#if defined(_WIN32)
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

#define IDLE_WAIT_US 60000000

enum {
  TIMER_WAITING = 0,
  TIMER_IN_CALLBACK,
  TIMER_IN_CALLBACK_ENDED, /* by itself */
  TIMER_ENDED
};

struct xe_timer {
  mpsc_stack_node_t link; /* first: on its way to the thread */
  xe_timer_queue *queue;  /* not to be used once it has ended */
  void (*callback)(void *);
  void *userdata;
  int64_t due, interval; /* in microseconds */
  retro_atomic_int_t state;
  retro_atomic_int_t users; /* the queue is one until it has ended */
  xe_timer *next;
};

struct xe_timer_queue {
  mpsc_stack_t added;
  retro_atomic_int_t stopped, cancelled;
  retro_eventcount_t changed;
  xe_pause_gate *gate;
  sthread_t *thread;
  void (*started)(void);
  xe_timer_heap waiting; /* the thread's */
#if defined(_WIN32)
  /* Waits of an event count are as coarse as the system's tick. */
  HANDLE wake, due;
#endif
};

/* Of no queue, as a timer may be released after its queue is gone. */
static xe_pointer_pool spare_timers;

void xe_timer_retain(xe_timer *timer) {
  retro_atomic_fetch_add_int(&timer->users, 1);
}

void xe_timer_release(xe_timer *timer) {
  if (retro_atomic_fetch_sub_int(&timer->users, 1) != 1) return;
  if (!xe_pointer_pool_put(&spare_timers, timer)) free(timer);
}

/* The queue is done with it. */
static void end_timer(xe_timer *timer) {
  retro_atomic_store_release_int(&timer->state, TIMER_ENDED);
  xe_timer_release(timer);
}

static void keep_timer(xe_timer_queue *queue, xe_timer *timer) {
  if (!xe_timer_heap_push(&queue->waiting, timer->due, timer))
    end_timer(timer);
}

/* What was added since, in the order it came. */
static int take_added(xe_timer_queue *queue) {
  mpsc_stack_node_t *node = mpsc_stack_reverse(mpsc_stack_drain(&queue->added));
  if (!node) return 0;
  while (node) {
    xe_timer *const timer = (xe_timer *)node;
    node = node->next;
    keep_timer(queue, timer);
  }
  return 1;
}

static void wake_thread(xe_timer_queue *queue) {
  retro_eventcount_notify(&queue->changed);
#if defined(_WIN32)
  if (!sthread_isself(queue->thread)) SetEvent(queue->wake);
#endif
}

static int has_news(xe_timer_queue *queue) {
  return take_added(queue) || xe_pause_gate_is_paused(queue->gate) ||
      retro_atomic_load_acquire_int(&queue->cancelled) ||
      retro_atomic_load_acquire_int(&queue->stopped);
}

static int64_t time_left(const xe_timer_queue *queue) {
  return queue->waiting.count
      ? queue->waiting.entries[0].due - cpu_features_get_time_usec()
      : IDLE_WAIT_US;
}

/* Until the first is due or there is something new. */
static void wait_for_news(xe_timer_queue *queue) {
#if defined(_WIN32)
  LARGE_INTEGER due;
  HANDLE handles[2];
  int64_t left;
  /* Who adds one sets the event after that, so it is seen here or wakes. */
  if (has_news(queue)) return;
  left = time_left(queue);
  if (left <= 0) return;
  due.QuadPart = -left * 10;
  handles[0] = queue->wake;
  handles[1] = queue->due;
  if (queue->due &&
      SetWaitableTimer(queue->due, &due, 0, NULL, NULL, FALSE))
    WaitForMultipleObjects(2, handles, FALSE, INFINITE);
  else
    WaitForSingleObject(queue->wake, (DWORD)((left + 999) / 1000));
#else
  const int key = retro_eventcount_prepare_wait(&queue->changed);
  int64_t left;
  if (has_news(queue) || (left = time_left(queue)) <= 0)
    retro_eventcount_cancel_wait(&queue->changed);
  else
    retro_eventcount_commit_wait_timeout(&queue->changed, key, left);
#endif
}

static bool drop_ended(void *item) {
  xe_timer *const timer = (xe_timer *)item;
  if (retro_atomic_load_acquire_int(&timer->state) != TIMER_ENDED)
    return false;
  xe_timer_release(timer);
  return true;
}

static bool drop_any(void *item) {
  xe_timer *const timer = (xe_timer *)item;
  retro_atomic_cas_int(&timer->state, TIMER_WAITING, TIMER_ENDED);
  xe_timer_release(timer);
  return true;
}

static void call_due(xe_timer_queue *queue) {
  /* Those that go on wait here, so that each that is due has its turn. */
  xe_timer *again = NULL, **again_end = &again;
  while (queue->waiting.count && !xe_pause_gate_is_paused(queue->gate) &&
      !retro_atomic_load_acquire_int(&queue->stopped) &&
      time_left(queue) <= 0) {
    xe_timer *const timer = (xe_timer *)xe_timer_heap_pop(&queue->waiting);
    if (!retro_atomic_cas_int(&timer->state, TIMER_WAITING,
        TIMER_IN_CALLBACK)) {
      xe_timer_release(timer);
      continue;
    }
    timer->callback(timer->userdata);
    if (timer->interval &&
        retro_atomic_load_acquire_int(&timer->state) == TIMER_IN_CALLBACK) {
      timer->due += timer->interval;
      timer->next = NULL;
      *again_end = timer;
      again_end = &timer->next;
      retro_atomic_store_release_int(&timer->state, TIMER_WAITING);
    } else {
      end_timer(timer);
    }
    retro_eventcount_notify(&queue->changed);
  }
  while (again) {
    xe_timer *const timer = again;
    again = timer->next;
    keep_timer(queue, timer);
  }
}

static void run_timers(void *data) {
  xe_timer_queue *const queue = (xe_timer_queue *)data;
  if (queue->started) queue->started();
  while (!retro_atomic_load_acquire_int(&queue->stopped) &&
      xe_pause_gate_wait_index(queue->gate, 0)) {
    wait_for_news(queue);
    if (retro_atomic_load_relaxed_int(&queue->cancelled) &&
        retro_atomic_exchange_int(&queue->cancelled, 0))
      xe_timer_heap_sweep(&queue->waiting, drop_ended);
    call_due(queue);
  }
  retro_eventcount_thread_cleanup();
}

xe_timer_queue *xe_timer_queue_new(void (*started)(void)) {
  xe_timer_queue *const queue = (xe_timer_queue *)calloc(1, sizeof(*queue));
  if (!queue) return NULL;
  queue->started = started;
  mpsc_stack_init(&queue->added);
  if (!retro_eventcount_init(&queue->changed)) {
    free(queue);
    return NULL;
  }
  queue->gate = xe_pause_gate_new();
#if defined(_WIN32)
  queue->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
  queue->due = CreateWaitableTimerExW(NULL, NULL,
      CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (!queue->due) /* before Windows 10 1803 */
    queue->due = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);
  if (queue->gate && queue->wake)
#else
  if (queue->gate)
#endif
    queue->thread = sthread_create(run_timers, queue);
  if (queue->thread) return queue;
#if defined(_WIN32)
  if (queue->due) CloseHandle(queue->due);
  if (queue->wake) CloseHandle(queue->wake);
#endif
  if (queue->gate) xe_pause_gate_free(queue->gate);
  retro_eventcount_free(&queue->changed);
  free(queue);
  return NULL;
}

void xe_timer_queue_free(xe_timer_queue *queue) {
  uint32_t i;
  void *spare;
  if (!queue) return;
  retro_atomic_store_release_int(&queue->stopped, 1);
  xe_pause_gate_stop(queue->gate);
  wake_thread(queue);
  sthread_join(queue->thread);
  take_added(queue);
  for (i = 0; i < queue->waiting.count; ++i)
    end_timer((xe_timer *)queue->waiting.entries[i].item);
  xe_timer_heap_free(&queue->waiting);
#if defined(_WIN32)
  if (queue->due) CloseHandle(queue->due);
  CloseHandle(queue->wake);
#endif
  xe_pause_gate_free(queue->gate);
  retro_eventcount_free(&queue->changed);
  free(queue);
  while ((spare = xe_pointer_pool_take(&spare_timers))) free(spare);
}

xe_timer *xe_timer_queue_add(xe_timer_queue *queue, void (*callback)(void *),
    void *userdata, int64_t delay_us, int64_t interval_us) {
  xe_timer *timer = (xe_timer *)xe_pointer_pool_take(&spare_timers);
  if (!timer) timer = (xe_timer *)malloc(sizeof(*timer));
  if (!timer) return NULL;
  if (interval_us < 0) interval_us = 0;
  /* Not a call for each that was missed. */
  if (delay_us < -interval_us) delay_us = -interval_us;
  timer->queue = queue;
  timer->callback = callback;
  timer->userdata = userdata;
  timer->due = cpu_features_get_time_usec() + delay_us;
  timer->interval = interval_us;
  timer->next = NULL;
  retro_atomic_int_init(&timer->state, TIMER_WAITING);
  retro_atomic_int_init(&timer->users, 2);
  mpsc_stack_push(&queue->added, &timer->link);
  wake_thread(queue);
  return timer;
}

void xe_timer_disarm(xe_timer *timer) {
  xe_timer_queue *const queue = timer->queue;
  int state = retro_atomic_load_acquire_int(&timer->state);
  if (state == TIMER_ENDED) return;
  if (sthread_isself(queue->thread) &&
      (state == TIMER_IN_CALLBACK_ENDED ||
       retro_atomic_cas_int(&timer->state, TIMER_IN_CALLBACK,
           TIMER_IN_CALLBACK_ENDED)))
    return;
  for (;;) {
    int key;
    if (retro_atomic_cas_int(&timer->state, TIMER_WAITING, TIMER_ENDED)) {
      retro_atomic_store_release_int(&queue->cancelled, 1);
      wake_thread(queue);
      return;
    }
    /* The end of the callback wakes this. */
    key = retro_eventcount_prepare_wait(&queue->changed);
    state = retro_atomic_load_acquire_int(&timer->state);
    if (state == TIMER_IN_CALLBACK || state == TIMER_IN_CALLBACK_ENDED)
      retro_eventcount_commit_wait(&queue->changed, key);
    else
      retro_eventcount_cancel_wait(&queue->changed);
    if (state == TIMER_ENDED) return;
  }
}

int xe_timer_queue_pause(xe_timer_queue *queue, int64_t timeout_us) {
  if (sthread_isself(queue->thread)) return 0;
  xe_pause_gate_set(queue->gate, 1);
  wake_thread(queue);
  if (xe_pause_gate_wait_workers(queue->gate, 1, timeout_us)) return 1;
  xe_timer_queue_resume(queue);
  return 0;
}

void xe_timer_queue_resume(xe_timer_queue *queue) {
  xe_pause_gate_set(queue->gate, 0);
  wake_thread(queue);
}

int xe_timer_queue_disarm_all(xe_timer_queue *queue, int64_t timeout_us) {
  const int paused = xe_pause_gate_is_paused(queue->gate);
  if (!xe_timer_queue_pause(queue, timeout_us)) {
    if (paused && !sthread_isself(queue->thread))
      xe_pause_gate_set(queue->gate, 1);
    return 0;
  }
  /* The thread waits, so what it has is this one's. */
  take_added(queue);
  xe_timer_heap_sweep(&queue->waiting, drop_any);
  if (!paused) xe_timer_queue_resume(queue);
  return 1;
}
