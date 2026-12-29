/* Threads that post to workers which sleep when there is nothing. Every call is
 * run once, none is left while a worker sleeps, and one that takes long holds
 * up no other. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <rthreads/retro_eventcount.h>
#include <rthreads/rthreads.h>

#include "libretro/core_call_ring.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define WORKERS 4
#define POSTERS 4
#define CALLS 20000

static xe_call_ring ring;
static retro_eventcount_t events[WORKERS], finished;
static retro_atomic_int_t signals[WORKERS];
static retro_atomic_int_t stop, done, full, held;
static retro_atomic_int_t times[POSTERS * CALLS];
static char slow;

static void set(unsigned worker) {
  retro_atomic_store_release_int(&signals[worker], 1);
  retro_eventcount_notify(&events[worker]);
}

static void wake(void) {
  const int worker = xe_call_ring_wake(&ring);
  if (worker >= 0) set((unsigned)worker);
}

/* As an event that resets itself. */
static void wait_set(retro_eventcount_t *event, retro_atomic_int_t *signal) {
  for (;;) {
    const int key = retro_eventcount_prepare_wait(event);
    if (retro_atomic_exchange_int(signal, 0)) {
      retro_eventcount_cancel_wait(event);
      return;
    }
    retro_eventcount_commit_wait(event, key);
  }
}

static void wait_done(int count) {
  const int64_t end = cpu_features_get_time_usec() + 60000000;
  while (retro_atomic_load_acquire_int(&done) != count) {
    const int key = retro_eventcount_prepare_wait(&finished);
    const int64_t left = end - cpu_features_get_time_usec();
    CHECK(left > 0);
    if (retro_atomic_load_acquire_int(&done) != count)
      retro_eventcount_commit_wait_timeout(&finished, key, left);
    else
      retro_eventcount_cancel_wait(&finished);
  }
}

static void work(void *data) {
  const unsigned worker = (unsigned)(size_t)data;
  while (!retro_atomic_load_acquire_int(&stop)) {
    void *call = xe_call_ring_take(&ring);
    if (!call) {
      int woken;
      xe_call_ring_sleep(&ring, worker);
      call = xe_call_ring_take(&ring);
      if (!call && !retro_atomic_load_acquire_int(&stop))
        wait_set(&events[worker], &signals[worker]);
      woken = !xe_call_ring_stay(&ring, worker);
      if (!call) continue;
      if (woken) wake();
    }
    if (call == &slow) {
      retro_atomic_int_t *const signal = &held;
      wait_set(&finished, signal);
      continue;
    }
    retro_atomic_fetch_add_int((retro_atomic_int_t *)call, 1);
    retro_atomic_fetch_add_int(&done, 1);
    retro_eventcount_notify(&finished);
  }
  retro_eventcount_thread_cleanup();
}

static void post(void *data) {
  const size_t poster = (size_t)data;
  size_t i;
  for (i = 0; i < CALLS; ++i) {
    retro_atomic_int_t *const call = &times[poster * CALLS + i];
    if (xe_call_ring_post(&ring, (void *)call)) {
      wake();
    } else {
      /* Run by who posts it, as a full ring's is. */
      retro_atomic_fetch_add_int(&full, 1);
      retro_atomic_fetch_add_int(call, 1);
      retro_atomic_fetch_add_int(&done, 1);
      retro_eventcount_notify(&finished);
    }
  }
  retro_eventcount_thread_cleanup();
}

int main(void) {
  sthread_t *workers[WORKERS], *posters[POSTERS];
  size_t i;
  int round, expected = POSTERS * CALLS;

  xe_call_ring_init(&ring);
  CHECK(!xe_call_ring_take(&ring) && xe_call_ring_wake(&ring) == -1);
  for (round = 0; round < 3; ++round) {
    for (i = 0; i < XE_CALL_RING_SIZE; ++i)
      CHECK(xe_call_ring_post(&ring, (void *)&times[i]));
    CHECK(!xe_call_ring_post(&ring, (void *)&times[0]));
    for (i = 0; i < XE_CALL_RING_SIZE; ++i)
      CHECK(xe_call_ring_take(&ring) == (void *)&times[i]);
    CHECK(!xe_call_ring_take(&ring));
  }
  xe_call_ring_sleep(&ring, 2);
  xe_call_ring_sleep(&ring, 1);
  CHECK(xe_call_ring_wake(&ring) == 1 && !xe_call_ring_stay(&ring, 1));
  CHECK(xe_call_ring_stay(&ring, 2) && xe_call_ring_wake(&ring) == -1);
  /* The numbers wrap. */
  retro_atomic_store_release_int(&ring.posted, -(int)XE_CALL_RING_SIZE);
  retro_atomic_store_release_int(&ring.taken, -(int)XE_CALL_RING_SIZE);
  for (i = 0; i < XE_CALL_RING_SIZE; ++i)
    retro_atomic_store_release_int(&ring.places[i].turn,
        (int)i - (int)XE_CALL_RING_SIZE);
  for (i = 0; i < XE_CALL_RING_SIZE * 2; ++i) {
    CHECK(xe_call_ring_post(&ring, (void *)&times[i]));
    CHECK(xe_call_ring_take(&ring) == (void *)&times[i]);
  }

  CHECK(retro_eventcount_init(&finished));
  for (i = 0; i < WORKERS; ++i) CHECK(retro_eventcount_init(&events[i]));
  for (i = 0; i < WORKERS; ++i)
    CHECK((workers[i] = sthread_create(work, (void *)i)) != NULL);
  for (i = 0; i < POSTERS; ++i)
    CHECK((posters[i] = sthread_create(post, (void *)i)) != NULL);
  for (i = 0; i < POSTERS; ++i) sthread_join(posters[i]);
  wait_done(expected);
  for (i = 0; i < POSTERS * CALLS; ++i)
    CHECK(retro_atomic_load_acquire_int(&times[i]) == 1);

  /* One at a time, each of which some worker has to wake for, with all but one
   * of them held up. */
  for (i = 0; i < WORKERS - 1; ++i) {
    CHECK(xe_call_ring_post(&ring, &slow));
    wake();
  }
  for (i = 0; i < 2000; ++i) {
    CHECK(xe_call_ring_post(&ring, (void *)&times[i]));
    wake();
    wait_done(++expected);
  }
  retro_atomic_store_release_int(&stop, 1);
  for (i = 0; i < WORKERS; ++i) set((unsigned)i);
  for (i = 0; i < WORKERS - 1; ++i) {
    retro_atomic_store_release_int(&held, 1);
    retro_eventcount_notify(&finished);
    while (retro_atomic_load_acquire_int(&held)) {
    }
  }
  for (i = 0; i < WORKERS; ++i) sthread_join(workers[i]);
  for (i = 0; i < WORKERS; ++i) retro_eventcount_free(&events[i]);
  retro_eventcount_free(&finished);
  printf("PASS: %d calls by %d threads to %d workers, %d with the ring full\n",
      expected, POSTERS, WORKERS, retro_atomic_load_acquire_int(&full));
  return 0;
}
