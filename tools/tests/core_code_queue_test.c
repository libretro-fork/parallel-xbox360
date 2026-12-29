/* Threads that work through a queue which their own work adds to. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rthreads/rthreads.h>

#include "libretro/core_code_queue.h"

#define LOW 0x82000000u
#define THREADS 6

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

typedef struct work {
  xe_code_queue queue;
  retro_atomic_int_t *times; /* each was taken */
  uint32_t words;
  int spread; /* how many the work on one leads to */
} work;

static void run(void *data) {
  work *w = (work *)data;
  uint32_t address;
  while (xe_code_queue_take(&w->queue, &address)) {
    const uint32_t word = (address - LOW) / 4;
    int i;
    retro_atomic_fetch_add_int(&w->times[word], 1);
    /* Its own, some that others lead to as well, and some there are none of. */
    for (i = 1; i <= w->spread; ++i) {
      xe_code_queue_add(&w->queue, LOW + (word * (uint32_t)w->spread + i) * 4);
      xe_code_queue_add(&w->queue, LOW + (word / 2) * 4);
    }
    xe_code_queue_done(&w->queue);
  }
  retro_eventcount_thread_cleanup();
}

static void test(uint32_t words, uint32_t start, int spread, uint32_t expected) {
  sthread_t *threads[THREADS];
  work w;
  uint32_t i, taken = 0;
  memset(&w, 0, sizeof(w));
  w.words = words;
  w.spread = spread;
  w.times = (retro_atomic_int_t *)calloc(words, sizeof(*w.times));
  if (!w.times || !xe_code_queue_init(&w.queue, LOW, LOW + words * 4)) {
    CHECK(0);
    free((void *)w.times);
    return;
  }
  for (i = 0; i < start; ++i) CHECK(xe_code_queue_add(&w.queue, LOW + i * 4));
  if (start) CHECK(!xe_code_queue_add(&w.queue, LOW));
  CHECK(xe_code_queue_count(&w.queue) == start);
  for (i = 0; i < THREADS; ++i) threads[i] = sthread_create(run, &w);
  for (i = 0; i < THREADS; ++i) {
    if (threads[i]) sthread_join(threads[i]);
    else CHECK(0);
  }
  for (i = 0; i < words; ++i) {
    const int times = retro_atomic_load_acquire_int(&w.times[i]);
    CHECK(times == 0 || times == 1);
    taken += (uint32_t)times;
  }
  CHECK(taken == expected && xe_code_queue_count(&w.queue) == expected);
  xe_code_queue_free(&w.queue);
  free((void *)w.times);
}

int main(void) {
  xe_code_queue queue;
  int round;
  CHECK(!xe_code_queue_init(&queue, LOW, LOW));
  CHECK(!xe_code_queue_add(&queue, LOW));
  xe_code_queue_free(&queue);
  CHECK(xe_code_queue_init(&queue, LOW, LOW + 40));
  CHECK(!xe_code_queue_add(&queue, LOW - 4) && !xe_code_queue_add(&queue, 0));
  CHECK(!xe_code_queue_add(&queue, LOW + 40));
  CHECK(!xe_code_queue_add(&queue, LOW + 2));
  xe_code_queue_free(&queue);
  for (round = 0; round < 12; ++round) {
    test(100, 0, 0, 0);
    test(1, 1, 3, 1);             /* more threads than there can be work */
    test(3000, 1, 1, 3000);       /* one leads to one: all but one wait */
    test(3000, 1, 2, 3000);
    test(3000, 3000, 2, 3000);
    test(3000, 7, 0, 7);
  }
  if (failures) return 1;
  printf("core_code_queue_test: ok\n");
  return 0;
}
