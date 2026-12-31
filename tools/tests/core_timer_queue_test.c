/* Timers that come when they are due and not after they were ended. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <retro_atomic.h>
#include <rthreads/retro_eventcount.h>
#include <rthreads/rthreads.h>

#include "libretro/core_timer_queue.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define HOUR 3600000000.0
#define MANY 3000

static xe_timer_queue *queue;
static retro_eventcount_t changed;
static retro_atomic_int_t calls, started;
static int order[8], ordered;
static xe_timer *own;
static int64_t called_at;

static void call(void *data) {
  (void)data;
  retro_atomic_fetch_add_int(&calls, 1);
  retro_eventcount_notify(&changed);
}

static void never(void *data) {
  (void)data;
  CHECK(0);
}

static void call_in_order(void *data) {
  order[ordered++] = *(int *)data;
  called_at = cpu_features_get_time_usec();
  call(NULL);
}

static void end_itself(void *data) {
  (void)data;
  xe_timer_disarm(own);
  xe_timer_disarm(own);
  call(NULL);
}

/* The callback sets the next, as a guest's routine may. */
static void set_next(void *data) {
  const int left = *(int *)data;
  if (left) {
    xe_timer *next;
    *(int *)data = left - 1;
    next = xe_timer_queue_add(queue, set_next, data, 0, 0);
    CHECK(next);
    xe_timer_release(next);
  }
  call(NULL);
}

static void on_start(void) { retro_atomic_fetch_add_int(&started, 1); }

static void wait_calls(int count) {
  const int64_t end = cpu_features_get_time_usec() + 20000000;
  while (retro_atomic_load_acquire_int(&calls) < count) {
    const int key = retro_eventcount_prepare_wait(&changed);
    const int64_t left = end - cpu_features_get_time_usec();
    CHECK(left > 0);
    if (retro_atomic_load_acquire_int(&calls) < count)
      retro_eventcount_commit_wait_timeout(&changed, key, left);
    else
      retro_eventcount_cancel_wait(&changed);
  }
}

/* Sets and ends timers for as long as others do. No call may come once one was
 * ended, though its data is gone by then. */
static void set_and_end(void *data) {
  unsigned i;
  (void)data;
  for (i = 0; i < 3000; ++i) {
    retro_atomic_int_t *const live =
        (retro_atomic_int_t *)calloc(1, sizeof(*live));
    xe_timer *timer;
    CHECK(live);
    timer = xe_timer_queue_add(queue, call, (void *)live, i % 3 * 50,
        i % 2 ? 20 : 0);
    CHECK(timer);
    if (i % 7 == 0) xe_timer_disarm(timer);
    xe_timer_disarm(timer);
    xe_timer_release(timer);
    free((void *)live);
  }
  retro_eventcount_thread_cleanup();
}

int main(void) {
  static xe_timer *timers[MANY];
  static int numbers[] = {0, 1, 2, 3, 4};
  sthread_t *threads[4];
  xe_timer *kept;
  int64_t start;
  int i, chain = 500;
  CHECK(retro_eventcount_init(&changed));
  CHECK((queue = xe_timer_queue_new(on_start)) != NULL);

  /* By when they are due, and those due at once as they came. */
  CHECK(xe_timer_queue_pause(queue, 5000000));
  CHECK(retro_atomic_load_acquire_int(&started) == 1);
  start = cpu_features_get_time_usec();
  timers[0] = xe_timer_queue_add(queue, call_in_order, &numbers[3], 30000, 0);
  timers[1] = xe_timer_queue_add(queue, call_in_order, &numbers[1], 10000, 0);
  timers[2] = xe_timer_queue_add(queue, call_in_order, &numbers[2], 20000, 0);
  timers[3] = xe_timer_queue_add(queue, call_in_order, &numbers[0], -5, 0);
  CHECK(!retro_atomic_load_acquire_int(&calls));
  xe_timer_queue_resume(queue);
  wait_calls(4);
  for (i = 0; i < 4; ++i) {
    CHECK(order[i] == i);
    xe_timer_disarm(timers[i]);
    xe_timer_release(timers[i]);
  }
  CHECK(called_at - start >= 30000);

  /* Again and again, until it is ended. */
  retro_atomic_store_release_int(&calls, 0);
  start = cpu_features_get_time_usec();
  timers[0] = xe_timer_queue_add(queue, call, NULL, 1000, 1000);
  wait_calls(20);
  CHECK(cpu_features_get_time_usec() - start >= 20000);
  xe_timer_disarm(timers[0]);
  i = retro_atomic_load_acquire_int(&calls);
  xe_timer_release(timers[0]);

  /* By itself. */
  CHECK(xe_timer_queue_pause(queue, 5000000));
  own = xe_timer_queue_add(queue, end_itself, NULL, 0, 1);
  CHECK(retro_atomic_load_acquire_int(&calls) == i);
  xe_timer_queue_resume(queue);
  wait_calls(i + 1);
  xe_timer_disarm(own);
  CHECK(retro_atomic_load_acquire_int(&calls) == i + 1);
  xe_timer_release(own);

  /* Many at once, with the thread stopped: none is lost. There was room for
   * 512. */
  retro_atomic_store_release_int(&calls, 0);
  CHECK(xe_timer_queue_pause(queue, 5000000));
  for (i = 0; i < MANY; ++i) {
    timers[i] = xe_timer_queue_add(queue, i % 3 ? call : never, NULL, 0, 0);
    CHECK(timers[i]);
    if (i % 3 == 0) xe_timer_disarm(timers[i]);
  }
  CHECK(!retro_atomic_load_acquire_int(&calls));
  xe_timer_queue_resume(queue);
  wait_calls(MANY - MANY / 3);
  for (i = 0; i < MANY; ++i) xe_timer_release(timers[i]);

  retro_atomic_store_release_int(&calls, 0);
  kept = xe_timer_queue_add(queue, set_next, &chain, 0, 0);
  wait_calls(501);
  xe_timer_release(kept);

  for (i = 0; i < 4; ++i)
    CHECK((threads[i] = sthread_create(set_and_end, NULL)) != NULL);
  for (i = 0; i < 4; ++i) sthread_join(threads[i]);

  /* All at once, those not due and one that goes on; then it is as before. */
  for (i = 0; i < 2; ++i) {
    int j;
    if (i) CHECK(xe_timer_queue_pause(queue, 5000000));
    for (j = 0; j < 100; ++j)
      timers[j] = xe_timer_queue_add(queue, never, NULL, (int64_t)HOUR, j % 2);
    retro_atomic_store_release_int(&calls, 0);
    timers[100] = xe_timer_queue_add(queue, call, NULL, 0, 50);
    if (!i) wait_calls(3);
    CHECK(xe_timer_queue_disarm_all(queue, 5000000));
    retro_atomic_store_release_int(&calls, 0);
    for (j = 0; j <= 100; ++j) {
      xe_timer_disarm(timers[j]);
      xe_timer_release(timers[j]);
    }
    kept = xe_timer_queue_add(queue, call, NULL, 0, 0);
    if (i) {
      CHECK(!retro_atomic_load_acquire_int(&calls)); /* still paused */
      xe_timer_queue_resume(queue);
    }
    wait_calls(1);
    xe_timer_disarm(kept);
    xe_timer_release(kept);
    CHECK(retro_atomic_load_acquire_int(&calls) == 1);
  }

  /* The queue goes first. */
  kept = xe_timer_queue_add(queue, never, NULL, (int64_t)HOUR, 0);
  timers[0] = xe_timer_queue_add(queue, never, NULL, (int64_t)HOUR, 5);
  xe_timer_retain(kept);
  xe_timer_release(kept);
  xe_timer_release(timers[0]);
  xe_timer_queue_free(queue);
  xe_timer_disarm(kept);
  xe_timer_release(kept);
  /* And one that is paused. */
  CHECK((queue = xe_timer_queue_new(NULL)) != NULL);
  CHECK(xe_timer_queue_pause(queue, 5000000));
  xe_timer_release(xe_timer_queue_add(queue, never, NULL, 0, 0));
  xe_timer_queue_free(queue);
  xe_timer_queue_free(NULL);
  retro_eventcount_free(&changed);
  puts("PASS: timers in order, repeated, ended, paused and outliving a queue");
  return 0;
}
