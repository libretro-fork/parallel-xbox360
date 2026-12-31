/* Calls in a lane, who waits for what lets one through, and the drive's time,
 * each also from several threads at once. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>
#include <rthreads/rthreads.h>

#include "libretro/core_call_lane.h"
#include "libretro/core_drive_time.h"
#include "libretro/core_waiter_queue.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define THREADS 4
#define CALLS 20000

typedef struct call {
  mpsc_stack_node_t link; /* first */
  int thread, number;
} call;

static xe_call_lane lane;
static call calls[THREADS][CALLS];
static int seen[THREADS]; /* of who runs the lane: no two do */
static long ran;
static retro_atomic_int_t inside;

static int run_one(void) {
  call *const next = (call *)xe_call_lane_first(&lane);
  CHECK(retro_atomic_fetch_add_int(&inside, 1) == 0);
  CHECK(next->number == seen[next->thread]);
  ++seen[next->thread];
  ++ran;
  next->link.next = NULL;
  retro_atomic_fetch_sub_int(&inside, 1);
  return xe_call_lane_done(&lane);
}

static void bring_calls(void *data) {
  const int thread = (int)((call(*)[CALLS])data - calls);
  int i;
  for (i = 0; i < CALLS; ++i) {
    calls[thread][i].thread = thread;
    calls[thread][i].number = i;
    if (xe_call_lane_add(&lane, &calls[thread][i].link))
      while (run_one()) {}
  }
}

static void in_threads(void (*work)(void *)) {
  sthread_t *threads[THREADS];
  int i;
  for (i = 0; i < THREADS; ++i)
    CHECK((threads[i] = sthread_create(work, &calls[i])) != NULL);
  for (i = 0; i < THREADS; ++i) sthread_join(threads[i]);
}

static void test_lane(void) {
  int i;
  xe_call_lane_init(&lane);
  retro_atomic_int_init(&inside, 0);
  /* The second and the third are left in it, and come in their order. */
  for (i = 0; i < 3; ++i) {
    calls[0][i].number = i;
    CHECK(xe_call_lane_add(&lane, &calls[0][i].link) == !i);
  }
  CHECK(run_one());
  calls[0][3].number = 3;
  CHECK(!xe_call_lane_add(&lane, &calls[0][3].link));
  CHECK(run_one() && run_one() && !run_one());
  /* It is empty again. */
  calls[0][4].number = 4;
  CHECK(xe_call_lane_add(&lane, &calls[0][4].link) && !run_one());
  seen[0] = 0;
  ran = 0;
  in_threads(bring_calls);
  CHECK(ran == (long)THREADS * CALLS);
  for (i = 0; i < THREADS; ++i) CHECK(seen[i] == CALLS);
}

static xe_waiter_queue queue;
static retro_atomic_int_t stop_asking;

static void ask(void *data) {
  long passed = 0;
  while (!retro_atomic_load_acquire_int(&stop_asking))
    passed += xe_waiter_queue_may_pass(&queue, data);
  CHECK(passed >= 0);
}

static void test_waiters(void) {
  int who[8], i;
  sthread_t *asks;
  xe_waiter_queue_init(&queue);
  CHECK(!xe_waiter_queue_first(&queue));
  CHECK(xe_waiter_queue_may_pass(&queue, &who[0]));
  for (i = 0; i < 6; ++i) xe_waiter_queue_add(&queue, &who[i]);
  xe_waiter_queue_add(&queue, &who[0]); /* keeps its place */
  CHECK(xe_waiter_queue_first(&queue) == &who[0]);
  CHECK(xe_waiter_queue_may_pass(&queue, &who[0]));
  CHECK(!xe_waiter_queue_may_pass(&queue, &who[1]));
  CHECK(!xe_waiter_queue_may_pass(&queue, &who[7]));
  CHECK(xe_waiter_queue_remove(&queue, &who[1])); /* from the middle */
  CHECK(xe_waiter_queue_remove(&queue, &who[7])); /* not in it */
  CHECK(xe_waiter_queue_first(&queue) == &who[0]);
  CHECK(xe_waiter_queue_remove(&queue, &who[0]));
  CHECK(xe_waiter_queue_first(&queue) == &who[2]);
  for (i = 2; i < 6; ++i)
    CHECK(xe_waiter_queue_remove(&queue, &who[i]) == (i != 5));
  CHECK(!xe_waiter_queue_first(&queue));
  /* Asked while it changes. */
  retro_atomic_int_init(&stop_asking, 0);
  asks = sthread_create(ask, &who[3]);
  CHECK(asks);
  for (i = 0; i < 100000; ++i) {
    xe_waiter_queue_add(&queue, &who[i % 7]);
    if (i % 3) xe_waiter_queue_remove(&queue, &who[(i * 5) % 7]);
  }
  retro_atomic_store_release_int(&stop_asking, 1);
  sthread_join(asks);
  xe_waiter_queue_free(&queue);
}

static xe_drive_time drive;

static void ask_drive(void *data) {
  int i;
  for (i = 0; i < 100; ++i) xe_drive_time_reserve(&drive, data, 0, 350, 1000);
}

static void test_drive(void) {
  int file, other, i;
  uint64_t at;
  xe_drive_time_init(&drive);
  /* 6 ms to get there, 35000 bytes in each. */
  CHECK(xe_drive_time_reserve(&drive, &file, 0, 70000, 1000) == 1008);
  /* It goes on from there: no seek, and after the first. */
  CHECK(xe_drive_time_reserve(&drive, &file, 70000, 35000, 1000) == 1009);
  CHECK(xe_drive_time_reserve(&drive, &file, 0, 35000, 1000) == 1016);
  CHECK(xe_drive_time_reserve(&drive, &other, 35000, 35000, 1000) == 1023);
  /* Short ones add up. */
  for (i = 0; i < 99; ++i)
    CHECK(xe_drive_time_reserve(&drive, &other, 70000 + (uint64_t)i * 350, 350,
        1000) == 1023);
  CHECK(xe_drive_time_reserve(&drive, &other, 70000 + 99 * 350, 350, 1000) ==
      1024);
  /* Later it is free again. */
  CHECK(xe_drive_time_reserve(&drive, &other, 105000, 0, 5000) == 5000);
  /* No more than four seconds, and this one's, in advance. */
  for (i = 0; i < 20; ++i)
    at = xe_drive_time_reserve(&drive, &file, 0, 35000000, 5000);
  CHECK(at == 5000 + 4000 + 1006);
  xe_drive_time_init(&drive);
  in_threads(ask_drive);
  /* None is lost: each is a seek and 10 us. */
  CHECK(xe_drive_time_reserve(&drive, &file, 1, 0, 1000) ==
      1000 + THREADS * 100 * 6 + THREADS + 6);
}

int main(void) {
  test_lane();
  test_waiters();
  test_drive();
  puts("PASS lanes, waiters and drives");
  return 0;
}
