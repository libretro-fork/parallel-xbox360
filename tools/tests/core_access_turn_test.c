/* libretro/core_access_calls.h and core_xma_turn.h under threads: nobody is
 * called who has left, and no context is decoded once the title took back its
 * kick and waited, or while it clears it. */
#include <stdio.h>
#include <stdlib.h>

#include <rthreads/rthreads.h>

#include "libretro/core_access_calls.h"
#include "libretro/core_xma_turn.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

static retro_atomic_int_t stop;

typedef struct user {
  retro_atomic_int_t here, called;
} user;

static xe_access_calls calls;

static void called(void *context) {
  user *of = (user *)context;
  CHECK(retro_atomic_load_acquire_int(&of->here));
  retro_atomic_fetch_add_int(&of->called, 1);
  CHECK(retro_atomic_load_acquire_int(&of->here));
}

static void caller(void *data) {
  (void)data;
  while (!retro_atomic_load_acquire_int(&stop)) {
    int live = xe_access_calls_borrow(&calls);
    const xe_access_call *call;
    while ((call = xe_access_calls_next(&calls, &live)) != NULL)
      ((void (*)(void *))call->callback)(call->context);
    xe_access_calls_return(&calls);
  }
}

static void comer(void *data) {
  user *self = (user *)data;
  int i;
  for (i = 0; i < 3000; ++i) {
    const int before = retro_atomic_load_acquire_int(&self->called);
    xe_access_call *call;
    retro_atomic_store_release_int(&self->here, 1);
    call = xe_access_calls_add(&calls, (void (*)(void))called, self);
    CHECK(call);
    while (i % 16 == 0 &&
        retro_atomic_load_acquire_int(&self->called) == before) {}
    xe_access_calls_remove(&calls, call);
    retro_atomic_store_release_int(&self->here, 0);
  }
}

static void test_calls(void) {
  static user users[3], all[XE_ACCESS_CALLS];
  xe_access_call *held[XE_ACCESS_CALLS];
  sthread_t *threads[6];
  int i, live;
  CHECK(xe_access_calls_init(&calls));
  for (i = 0; i < XE_ACCESS_CALLS; ++i)
    CHECK((held[i] = xe_access_calls_add(&calls, (void (*)(void))called,
        &all[i])) != NULL);
  CHECK(!xe_access_calls_add(&calls, (void (*)(void))called, &all[0]));
  xe_access_calls_remove(&calls, held[2]);
  live = xe_access_calls_borrow(&calls);
  for (i = 0; i < XE_ACCESS_CALLS; ++i)
    if (i != 2) CHECK(xe_access_calls_next(&calls, &live)->context == &all[i]);
  CHECK(!xe_access_calls_next(&calls, &live));
  xe_access_calls_return(&calls);
  CHECK(xe_access_calls_add(&calls, (void (*)(void))called, &all[2]) ==
      held[2]);
  for (i = 0; i < XE_ACCESS_CALLS; ++i) xe_access_calls_remove(&calls, held[i]);
  retro_atomic_int_init(&stop, 0);
  for (i = 0; i < 3; ++i) CHECK(threads[i] = sthread_create(caller, NULL));
  for (i = 0; i < 3; ++i) CHECK(threads[3 + i] = sthread_create(comer, &users[i]));
  for (i = 0; i < 3; ++i) sthread_join(threads[3 + i]);
  retro_atomic_store_release_int(&stop, 1);
  for (i = 0; i < 3; ++i) {
    sthread_join(threads[i]);
    CHECK(retro_atomic_load_acquire_int(&users[i].called) > 100);
  }
  CHECK(!retro_atomic_load_acquire_int(&calls.taken));
  xe_access_calls_free(&calls);
}

#define CONTEXTS 4
static xe_xma_turn turns[CONTEXTS];
/* The title's memory, which it may take away: 1 while it is to be decoded. */
static int memory[CONTEXTS];
static retro_atomic_int_t decoded[CONTEXTS];

static void decoder(void *data) {
  (void)data;
  while (!retro_atomic_load_acquire_int(&stop)) {
    int i;
    for (i = 0; i < CONTEXTS; ++i) {
      int k;
      if (xe_xma_turn_decode(&turns[i]) <= 0) continue;
      for (k = 0; k < 20; ++k) CHECK(memory[i] == 1);
      retro_atomic_fetch_add_int(&decoded[i], 1);
      xe_xma_turn_end(&turns[i], XE_XMA_DECODES);
    }
  }
}

static void title(void *data) {
  const int i = (int)((char *)data - (char *)memory);
  int round;
  for (round = 0; round < 20000; ++round) {
    const int before = retro_atomic_load_acquire_int(&decoded[i]);
    memory[i] = 1;
    xe_xma_turn_kick(&turns[i]);
    if (round % 3 == 0) {
      /* Each kick is decoded, if it is left alone. */
      while (retro_atomic_load_acquire_int(&decoded[i]) == before) {}
    }
    xe_xma_turn_take_kick(&turns[i]);
    if (round % 2) {
      xe_xma_turn_wait(&turns[i]);
      CHECK(!xe_xma_turn_is(&turns[i], XE_XMA_DECODES | XE_XMA_KICKED));
      memory[i] = 2;
    } else {
      xe_xma_turn_clear(&turns[i]);
      memory[i] = 2;
      xe_xma_turn_end(&turns[i], XE_XMA_CLEARS);
    }
  }
}

static void test_turns(void) {
  sthread_t *threads[CONTEXTS + 1];
  xe_xma_turn turn;
  int i;
  CHECK(xe_xma_turn_init(&turn));
  CHECK(!xe_xma_turn_decode(&turn));
  xe_xma_turn_clear(&turn);
  CHECK(!xe_xma_turn_decode(&turn));
  xe_xma_turn_kick(&turn);
  CHECK(xe_xma_turn_decode(&turn) == -1); /* to look again */
  xe_xma_turn_end(&turn, XE_XMA_CLEARS);
  CHECK(xe_xma_turn_decode(&turn) == 1);
  xe_xma_turn_kick(&turn);
  xe_xma_turn_end(&turn, XE_XMA_DECODES);
  CHECK(xe_xma_turn_is(&turn, XE_XMA_KICKED)); /* not lost */
  xe_xma_turn_take_kick(&turn);
  CHECK(!xe_xma_turn_decode(&turn));
  xe_xma_turn_free(&turn);
  retro_atomic_int_init(&stop, 0);
  for (i = 0; i < CONTEXTS; ++i) CHECK(xe_xma_turn_init(&turns[i]));
  CHECK(threads[CONTEXTS] = sthread_create(decoder, NULL));
  for (i = 0; i < CONTEXTS; ++i)
    CHECK(threads[i] = sthread_create(title, (char *)memory + i));
  for (i = 0; i < CONTEXTS; ++i) sthread_join(threads[i]);
  retro_atomic_store_release_int(&stop, 1);
  sthread_join(threads[CONTEXTS]);
  for (i = 0; i < CONTEXTS; ++i) xe_xma_turn_free(&turns[i]);
}

int main(void) {
  test_calls();
  test_turns();
  printf("Access callbacks and XMA turns: none is called or decoded late\n");
  return 0;
}
