/* Procedure calls that wait once, in order, until they are run or taken back,
 * and things to be done later that hold up nothing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>
#include <rthreads/rthreads.h>

#include "libretro/core_dpc_queue.h"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      fflush(stdout); \
      exit(1); \
    } \
  } while (0)

static int pops(xe_dpc_queue *q, uint32_t dpc, uint32_t arg1, uint32_t arg2) {
  uint32_t got[3];
  return xe_dpc_queue_pop(q, &got[0], &got[1], &got[2]) && got[0] == dpc &&
      got[1] == arg1 && got[2] == arg2;
}
static int empty(xe_dpc_queue *q) {
  uint32_t got[3];
  return !xe_dpc_queue_pop(q, &got[0], &got[1], &got[2]);
}

static void test_calls(void) {
  xe_dpc_queue q;
  uint32_t i;
  xe_dpc_queue_init(&q);
  CHECK(empty(&q) && !xe_dpc_queue_remove(&q, 4) && !xe_dpc_queue_has(&q, 4));
  /* Once each, with the first arguments, in order. */
  for (i = 0; i < 1000; ++i) CHECK(xe_dpc_queue_push(&q, 0x1000 + i * 4, i, ~i));
  for (i = 0; i < 1000; ++i) CHECK(!xe_dpc_queue_push(&q, 0x1000 + i * 4, 9, 9));
  for (i = 0; i < 1000; i += 3) {
    CHECK(xe_dpc_queue_remove(&q, 0x1000 + i * 4));
    CHECK(!xe_dpc_queue_remove(&q, 0x1000 + i * 4));
  }
  for (i = 0; i < 1000; ++i) {
    CHECK(xe_dpc_queue_has(&q, 0x1000 + i * 4) == (i % 3 != 0));
    if (i % 3) CHECK(pops(&q, 0x1000 + i * 4, i, ~i));
  }
  CHECK(empty(&q));
  /* Again as soon as it was taken out, or back, with new arguments. */
  CHECK(xe_dpc_queue_push(&q, 8, 1, 2) && pops(&q, 8, 1, 2));
  CHECK(xe_dpc_queue_push(&q, 8, 3, 4) && xe_dpc_queue_push(&q, 12, 5, 6));
  CHECK(xe_dpc_queue_remove(&q, 8) && xe_dpc_queue_push(&q, 8, 7, 8));
  CHECK(pops(&q, 8, 7, 8) && pops(&q, 12, 5, 6) && empty(&q));
  CHECK(xe_dpc_queue_push(&q, 8, 3, 4) && xe_dpc_queue_push(&q, 16, 3, 4));
  xe_dpc_queue_free(&q);
  CHECK(empty(&q));
}

#define PUSHERS 3
#define CALLS 7
#define ROUNDS 60000
typedef struct shared {
  xe_dpc_queue q;
  retro_atomic_int_t queued[CALLS], ended[CALLS], working;
} shared;
typedef struct pusher {
  shared *s;
  uint32_t seed;
  sthread_t *thread;
} pusher;
static void push_and_take_back(void *opaque) {
  pusher *p = (pusher *)opaque;
  uint32_t i, x = p->seed;
  for (i = 0; i < ROUNDS; ++i) {
    uint32_t which;
    x = x * 1664525u + 1013904223u;
    which = (x >> 16) % CALLS;
    if ((x >> 28) < 11) {
      if (xe_dpc_queue_push(&p->s->q, which * 4, x, ~x))
        retro_atomic_fetch_add_int(&p->s->queued[which], 1);
    } else if (xe_dpc_queue_remove(&p->s->q, which * 4)) {
      retro_atomic_fetch_add_int(&p->s->ended[which], 1);
    }
  }
  retro_atomic_fetch_sub_int(&p->s->working, 1);
}
/* Each that was queued is run or taken back, once. */
static void test_threads(void) {
  shared s;
  pusher p[PUSHERS];
  uint32_t dpc, arg1, arg2, ran = 0;
  int i, last;
  memset(&s, 0, sizeof(s));
  xe_dpc_queue_init(&s.q);
  for (i = 0; i < CALLS; ++i) {
    retro_atomic_int_init(&s.queued[i], 0);
    retro_atomic_int_init(&s.ended[i], 0);
  }
  retro_atomic_int_init(&s.working, PUSHERS);
  for (i = 0; i < PUSHERS; ++i) {
    p[i].s = &s;
    p[i].seed = 77 + (uint32_t)i;
    p[i].thread = sthread_create(push_and_take_back, &p[i]);
    CHECK(p[i].thread);
  }
  do {
    last = !retro_atomic_load_acquire_int(&s.working);
    while (xe_dpc_queue_pop(&s.q, &dpc, &arg1, &arg2)) {
      CHECK(dpc < CALLS * 4 && arg2 == ~arg1 && (arg1 >> 16) % CALLS == dpc / 4);
      retro_atomic_fetch_add_int(&s.ended[dpc / 4], 1);
      ++ran;
    }
  } while (!last);
  for (i = 0; i < PUSHERS; ++i) sthread_join(p[i].thread);
  for (i = 0; i < CALLS; ++i) {
    CHECK(retro_atomic_load_acquire_int(&s.queued[i]) ==
        retro_atomic_load_acquire_int(&s.ended[i]));
    CHECK(!xe_dpc_queue_has(&s.q, (uint32_t)i * 4));
  }
  CHECK(ran);
  xe_dpc_queue_free(&s.q);
}

static void test_later(void) {
  xe_later_queue q;
  xe_later items[6];
  int64_t wait;
  int i;
  xe_later_queue_init(&q);
  CHECK(!xe_later_queue_pop(&q, 5, &wait) && wait < 0);
  for (i = 0; i < 3; ++i) xe_later_queue_push(&q, &items[i], 100 + i);
  CHECK(!xe_later_queue_pop(&q, 60, &wait) && wait == 40);
  CHECK(!xe_later_queue_pop(&q, 99, &wait) && wait == 1);
  CHECK(xe_later_queue_pop(&q, 100, &wait) == &items[0]);
  CHECK(!xe_later_queue_pop(&q, 100, &wait) && wait == 1);
  for (i = 3; i < 6; ++i) xe_later_queue_push(&q, &items[i], 100 + i);
  /* All that are due by now are, one after another. */
  for (i = 1; i < 5; ++i)
    CHECK(xe_later_queue_pop(&q, 104, &wait) == &items[i]);
  CHECK(!xe_later_queue_pop(&q, 104, &wait) && wait == 1);
  xe_later_queue_push(&q, &items[0], 1000000);
  CHECK(xe_later_queue_pop(&q, INT64_MAX, &wait) == &items[5]);
  CHECK(xe_later_queue_pop(&q, INT64_MAX, &wait) == &items[0]);
  CHECK(!xe_later_queue_pop(&q, INT64_MAX, &wait) && wait < 0);
  xe_later_queue_push(&q, &items[2], 3);
  CHECK(xe_later_queue_pop(&q, 3, &wait) == &items[2]);
}

int main(void) {
  test_calls();
  test_threads();
  test_later();
  puts("PASS: procedure calls queued once, run once or taken back, and "
      "things due later");
  return 0;
}
