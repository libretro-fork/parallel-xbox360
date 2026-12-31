/* Stacks that fibers run on: how deep they get, their unusable page, and that
 * each is found again among many. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rthreads/rthreads.h>

#include "libretro/core_fiber_context.h"
#include "libretro/core_fiber_stack.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define SIZE (4 * 1024 * 1024)
#define MANY 200

static xe_fiber_context home, fiber;
static size_t depth;

/* A frame of about 1 KiB each, so that every page is touched. */
static unsigned dig(size_t left) {
  volatile unsigned char frame[1024];
  frame[0] = (unsigned char)left;
  frame[1023] = 1;
  if (left > sizeof(frame)) return dig(left - sizeof(frame)) + frame[1023];
  return frame[0];
}

/* One frame larger than what is there at first and what is added. */
static unsigned jump(void) {
  volatile unsigned char frame[768 * 1024];
  frame[0] = 5;
  return frame[0] + dig(64 * 1024);
}

static void run(void) {
  for (;;) {
    if (depth) dig(depth);
    else CHECK(jump());
    xe_fiber_context_switch(&home);
  }
}

static void run_to(size_t bytes) {
  xe_fiber_stack stack;
  CHECK(xe_fiber_stack_new(&stack, SIZE));
  CHECK(stack.usable >= SIZE && stack.usable < stack.total);
  CHECK((char *)stack.end == (char *)stack.base + stack.total);
  memset(&fiber, 0, sizeof(fiber));
  fiber.owner = &fiber;
  depth = bytes;
  CHECK(xe_fiber_context_reset(&fiber, stack.end,
      (char *)stack.end - stack.usable, run));
  xe_fiber_context_switch(&fiber);
  xe_fiber_context_switch(&fiber); /* what it took is still there */
  xe_fiber_context_destroy(&fiber);
  xe_fiber_stack_free(&stack);
  CHECK(!stack.base);
}

static void take_and_leave(void *data) {
  int i;
  (void)data;
  for (i = 0; i < 300; ++i) {
    xe_fiber_stack stack;
    CHECK(xe_fiber_stack_new(&stack, 65536));
    CHECK(xe_fiber_stack_overflowed(stack.base) == stack.usable);
    ((char *)stack.end)[-1] = 1;
    xe_fiber_stack_free(&stack);
  }
}

int main(void) {
  static xe_fiber_stack stacks[MANY];
  sthread_t *threads[4];
  int i, round, here;
  memset(&home, 0, sizeof(home));
  home.owner = &home;
  xe_fiber_context_adopt(&home);
  run_to(16 * 1024);
  run_to(SIZE / 4);
  run_to(SIZE / 2);
  run_to(0);
  for (round = 0; round < 2; ++round) {
    for (i = 0; i < MANY; ++i) CHECK(xe_fiber_stack_new(&stacks[i], 1 + i * 999));
    for (i = 0; i < MANY; ++i) {
      CHECK(xe_fiber_stack_overflowed(stacks[i].base) == stacks[i].usable);
      CHECK(!xe_fiber_stack_overflowed((char *)stacks[i].end - stacks[i].usable));
      CHECK(!xe_fiber_stack_overflowed((char *)stacks[i].end - 1));
    }
    CHECK(!xe_fiber_stack_overflowed(&here) && !xe_fiber_stack_overflowed(NULL));
    CHECK(xe_fiber_stacks_stop() == MANY);
    for (i = 0; i < MANY; ++i) xe_fiber_stack_free(&stacks[i]);
    CHECK(xe_fiber_stacks_stop() == 0);
    run_to(SIZE / 2); /* and it starts over */
  }
  for (i = 0; i < 4; ++i)
    CHECK((threads[i] = sthread_create(take_and_leave, NULL)) != NULL);
  for (i = 0; i < 4; ++i) sthread_join(threads[i]);
  CHECK(!xe_fiber_stack_new(&stacks[0], (size_t)-1) && !stacks[0].base);
  CHECK(xe_fiber_stacks_stop() == 0);
  puts("PASS fiber stacks");
  return 0;
}
