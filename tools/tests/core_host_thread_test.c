/* The core's host threads: held back and let go, waited for and left alone,
 * ended from further down, alerted, and named and ranked at any time. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>
#include <retro_timers.h>

#include "libretro/core_host_thread.h"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      fflush(stdout); \
      exit(1); \
    } \
  } while (0)

static retro_atomic_int_t ran, over;

static void run(void *how) {
  CHECK(xe_host_thread_alert());
  retro_atomic_fetch_add_int(&ran, 1);
  if (how) xe_host_thread_exit();
  retro_atomic_fetch_add_int(&over, 1);
}

static void end(xe_host_thread *thread) {
  CHECK(xe_waitable_wait(xe_host_thread_ended(thread), 20000, NULL) ==
      XE_WAIT_DONE);
  xe_host_thread_join(thread);
  xe_host_thread_join(thread);
}

static void test_ends(void) {
  int i, expected = 0;
  for (i = 0; i < 600; ++i) {
    const int held = i & 1, exits = i & 2;
    xe_host_thread *thread = xe_host_thread_start(run, exits ? &ran : NULL,
        (size_t)256 * 1024, held);
    CHECK(thread);
    xe_host_thread_set_name(thread, "a name l\303\251nger than there is room for");
    xe_host_thread_set_priority(thread, i % 5);
    CHECK(xe_host_thread_id(thread));
    if (held) {
      if (i % 64 == 1) retro_sleep(2);
      CHECK(retro_atomic_load_acquire_int(&ran) == i);
      CHECK(!xe_waitable_try(xe_host_thread_ended(thread)));
      CHECK(xe_host_thread_let_go(thread));
    }
    CHECK(!xe_host_thread_let_go(thread));
    end(thread);
    if (!exits) ++expected;
    CHECK(retro_atomic_load_acquire_int(&ran) == i + 1);
    CHECK(retro_atomic_load_acquire_int(&over) == expected);
    /* Of one that is gone too. */
    xe_host_thread_set_name(thread, "gone");
    xe_host_thread_set_priority(thread, 2);
    xe_host_thread_release(thread);
  }
}

/* Nobody waits for these, and some let go of themselves. */
static void own(void *slot) {
  xe_host_thread *thread = (xe_host_thread *)retro_atomic_exchange_ptr(
      (retro_atomic_ptr_t *)slot, NULL);
  if (thread) xe_host_thread_release(thread);
  retro_atomic_fetch_add_int(&over, 1);
}
static void test_left(void) {
  static retro_atomic_ptr_t slots[200];
  int i;
  retro_atomic_store_release_int(&over, 0);
  for (i = 0; i < 200; ++i) {
    xe_host_thread *thread = xe_host_thread_start(own, &slots[i],
        (size_t)256 * 1024, i & 1);
    CHECK(thread);
    if (i & 1) {
      (void)retro_atomic_exchange_ptr(&slots[i], thread);
      /* It may be gone before this returns, so by its own hand. */
      xe_host_thread_let_go(thread);
    } else {
      xe_host_thread_release(thread);
    }
  }
  for (i = 0; i < 20000 && retro_atomic_load_acquire_int(&over) < 200; ++i)
    retro_sleep(1);
  CHECK(retro_atomic_load_acquire_int(&over) == 200);
}

typedef struct sleeper {
  xe_waitable never;
  retro_atomic_int_t alerts, stop;
} sleeper;
static void sleep_on(void *opaque) {
  sleeper *s = (sleeper *)opaque;
  while (!retro_atomic_load_acquire_int(&s->stop)) {
    CHECK(xe_waitable_wait(&s->never, -1, xe_host_thread_alert()) ==
        XE_WAIT_ALERTED);
    retro_atomic_fetch_add_int(&s->alerts, 1);
  }
}
static void test_alerts(void) {
  sleeper s;
  xe_host_thread *thread;
  int i, j;
  CHECK(!xe_host_thread_alert());
  xe_waitable_init_event(&s.never, 0, 0);
  retro_atomic_int_init(&s.alerts, 0);
  retro_atomic_int_init(&s.stop, 0);
  thread = xe_host_thread_start(sleep_on, &s, (size_t)256 * 1024, 0);
  CHECK(thread);
  for (i = 0; i < 2000; ++i) {
    xe_host_thread_interrupt(thread);
    for (j = 0; retro_atomic_load_acquire_int(&s.alerts) <= i; ++j) {
      CHECK(j < 20000);
      if (j > 1000) retro_sleep(1);
    }
    CHECK(retro_atomic_load_acquire_int(&s.alerts) == i + 1);
  }
  retro_atomic_store_release_int(&s.stop, 1);
  xe_host_thread_interrupt(thread);
  end(thread);
  xe_host_thread_release(thread);
}

int main(void) {
  xe_waitables_start();
  xe_host_thread_name_self("test");
  test_ends();
  test_left();
  test_alerts();
  puts("PASS: host threads that end, end themselves, are left alone and "
      "alerted");
  return 0;
}
