/* Threads that go from processor to processor while others ask things of them,
 * objects that are signaled as somebody starts to wait, and what is behind a
 * lent pointer after it was taken back. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#define give_way() SwitchToThread()
#else
#include <sched.h>
#define give_way() sched_yield()
#endif

#include <retro_atomic.h>
#include <rthreads/rthreads.h>

#include "libretro/core_lent_pointer.h"
#include "libretro/core_thread_mail.h"
#include "libretro/core_wait_watch.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define CPUS 4
#define THREADS 64
#define ASKERS 3
#define ASKS 30000

enum { ARRIVED = 1, COUNT = 2, GO = 4 };

typedef struct guest {
  xe_thread_mail mail;
  int at;     /* its home's: where it is, -1 on its way */
  long moves; /* its home's */
  retro_atomic_int_t asked, answered, lent;
} guest;

static guest guests[THREADS];
static xe_mailbox boxes[CPUS];
static retro_atomic_int_t askers_left, stop;

static void ask(guest *g, int wanted) {
  /* As a reference: of the mail until it is opened, and one mail at most. */
  if (xe_thread_mail_ask(&g->mail, wanted)) {
    CHECK(retro_atomic_fetch_add_int(&g->lent, 1) == 0);
    xe_thread_mail_send(&g->mail, boxes);
  }
}

static void look(int cpu) {
  xe_thread_mail *mail = xe_mailbox_take(&boxes[cpu]);
  while (mail) {
    xe_thread_mail *const next = xe_thread_mail_next(mail);
    guest *const g = (guest *)mail->item;
    if (xe_thread_mail_home(mail) != cpu) {
      xe_thread_mail_send(mail, boxes);
    } else {
      int wanted;
      CHECK(retro_atomic_fetch_sub_int(&g->lent, 1) == 1);
      wanted = xe_thread_mail_open(mail);
      CHECK(wanted);
      if (wanted & ARRIVED) {
        CHECK(g->at == -1);
        g->at = cpu;
      }
      CHECK(g->at == cpu);
      if (wanted & COUNT)
        retro_atomic_store_release_int(&g->answered,
            retro_atomic_load_acquire_int(&g->asked));
      if (wanted & GO) {
        const int to = (cpu + 1 + (int)(g->moves++ % (CPUS - 1))) % CPUS;
        g->at = -1;
        if (xe_thread_mail_move(&g->mail, to, ARRIVED)) {
          CHECK(retro_atomic_fetch_add_int(&g->lent, 1) == 0);
          xe_thread_mail_send(&g->mail, boxes);
        }
      }
    }
    mail = next;
  }
}

static void run_cpu(void *data) {
  const int cpu = (int)((xe_mailbox *)data - boxes);
  while (!retro_atomic_load_acquire_int(&stop)) {
    look(cpu);
    give_way();
  }
}

static void run_asker(void *data) {
  unsigned seed = (unsigned)((char *)data - (char *)guests) + 1;
  int i;
  for (i = 0; i < ASKS; ++i) {
    guest *g;
    seed = seed * 1103515245u + 12345u;
    g = &guests[(seed >> 16) % THREADS];
    retro_atomic_fetch_add_int(&g->asked, 1);
    ask(g, seed & 0x8000u ? COUNT : COUNT | GO);
  }
  retro_atomic_fetch_sub_int(&askers_left, 1);
}

static void test_mail(void) {
  sthread_t *cpus[CPUS], *askers[ASKERS];
  long moves = 0;
  int i;
  for (i = 0; i < CPUS; ++i) mpsc_stack_init(&boxes[i]);
  for (i = 0; i < THREADS; ++i) {
    xe_thread_mail_init(&guests[i].mail, &guests[i]);
    guests[i].at = i % CPUS;
    CHECK(xe_thread_mail_home(&guests[i].mail) == XE_MAIL_NO_HOME);
    CHECK(xe_thread_mail_settle(&guests[i].mail, i % CPUS));
    CHECK(!xe_thread_mail_settle(&guests[i].mail, XE_MAIL_NEVER));
    CHECK(xe_thread_mail_home(&guests[i].mail) == i % CPUS);
  }
  /* What is asked in one go is answered in one go. */
  ask(&guests[0], GO);
  CHECK(!xe_thread_mail_ask(&guests[0].mail, COUNT));
  look(0);
  CHECK(guests[0].at == -1 && guests[0].moves == 1);
  /* Mail for where it was goes where it is. */
  ask(&guests[0], COUNT);
  look(1);
  CHECK(guests[0].at == 1);
  retro_atomic_int_init(&askers_left, ASKERS);
  for (i = 0; i < CPUS; ++i) CHECK((cpus[i] = sthread_create(run_cpu, &boxes[i])) != NULL);
  for (i = 0; i < ASKERS; ++i)
    CHECK((askers[i] = sthread_create(run_asker, (char *)guests + i)) != NULL);
  for (i = 0; i < ASKERS; ++i) sthread_join(askers[i]);
  for (i = 0; i < THREADS; ++i) {
    while (retro_atomic_load_acquire_int(&guests[i].answered) !=
        retro_atomic_load_acquire_int(&guests[i].asked)) give_way();
  }
  retro_atomic_store_release_int(&stop, 1);
  for (i = 0; i < CPUS; ++i) sthread_join(cpus[i]);
  /* What was still on its way. */
  {
    int again;
    do {
      again = 0;
      for (i = 0; i < CPUS; ++i) look(i);
      for (i = 0; i < CPUS; ++i) again |= !mpsc_stack_empty(&boxes[i]);
    } while (again);
  }
  for (i = 0; i < THREADS; ++i) {
    CHECK(guests[i].at == xe_thread_mail_home(&guests[i].mail));
    CHECK(!retro_atomic_load_acquire_int(&guests[i].lent));
    moves += guests[i].moves;
  }
  CHECK(moves > THREADS);
}

/* A signal is a count that goes up. Either the waiter sees it or who signals
 * sees the waiter, every time. */
#define ROUNDS 20000
static xe_wait_watch watch;
static retro_atomic_int_t signals, turn, missed[2];

static void run_waiter(void *data) {
  int i;
  (void)data;
  for (i = 1; i <= ROUNDS; ++i) {
    while (retro_atomic_load_acquire_int(&turn) != i * 3) give_way();
    xe_wait_watch_add(&watch, 2, 7);
    retro_atomic_thread_fence_seq_cst();
    retro_atomic_store_release_int(&missed[0],
        retro_atomic_load_acquire_int(&signals) != i);
    retro_atomic_fetch_add_int(&turn, 1);
    while (retro_atomic_load_acquire_int(&turn) != i * 3 + 2) give_way();
    xe_wait_watch_remove(&watch, 2);
  }
}

static void test_watch(void) {
  sthread_t *waiter;
  int i;
  xe_wait_watch_init(&watch);
  for (i = 0; i < XE_WAIT_WATCH_CPUS; ++i)
    CHECK(xe_wait_watch_priority(&watch, i) == -1);
  xe_wait_watch_add(&watch, 5, 0);
  CHECK(xe_wait_watch_priority(&watch, 5) == 0);
  CHECK(xe_wait_watch_priority(&watch, 4) == -1);
  xe_wait_watch_add(&watch, 5, 31);
  xe_wait_watch_add(&watch, 5, 9);
  CHECK(xe_wait_watch_priority(&watch, 5) == 31);
  xe_wait_watch_remove(&watch, 5);
  xe_wait_watch_remove(&watch, 5);
  CHECK(xe_wait_watch_priority(&watch, 5) == 31); /* not too low */
  xe_wait_watch_remove(&watch, 5);
  CHECK(xe_wait_watch_priority(&watch, 5) == -1);
  for (i = 0; i < 1000; ++i) xe_wait_watch_add(&watch, 0, 3);
  for (i = 0; i < 1000; ++i) {
    CHECK(xe_wait_watch_priority(&watch, 0) == 3);
    xe_wait_watch_remove(&watch, 0);
  }
  CHECK(xe_wait_watch_priority(&watch, 0) == -1);

  retro_atomic_int_init(&signals, 0);
  retro_atomic_int_init(&turn, 0);
  CHECK((waiter = sthread_create(run_waiter, NULL)) != NULL);
  for (i = 1; i <= ROUNDS; ++i) {
    int seen;
    retro_atomic_store_release_int(&turn, i * 3);
    retro_atomic_fetch_add_int(&signals, 1);
    retro_atomic_thread_fence_seq_cst();
    seen = xe_wait_watch_priority(&watch, 2) == 7;
    while (retro_atomic_load_acquire_int(&turn) != i * 3 + 1) give_way();
    CHECK(seen || !retro_atomic_load_acquire_int(&missed[0]));
    retro_atomic_store_release_int(&turn, i * 3 + 2);
    while (xe_wait_watch_priority(&watch, 2) != -1) give_way();
  }
  sthread_join(waiter);
}

static xe_lent_pointer lent;
static retro_atomic_int_t stop_looking;

static void run_looker(void *data) {
  long seen = 0;
  (void)data;
  while (!retro_atomic_load_acquire_int(&stop_looking)) {
    const int *const value = (const int *)xe_lent_pointer_borrow(&lent);
    if (value) {
      CHECK(*value == 1234);
      ++seen;
    }
    xe_lent_pointer_return(&lent);
  }
  CHECK(seen >= 0);
}

static void test_lent(void) {
  sthread_t *lookers[2];
  int i;
  xe_lent_pointer_init(&lent);
  CHECK(!xe_lent_pointer_borrow(&lent) && !xe_lent_pointer_settled(&lent));
  xe_lent_pointer_return(&lent);
  CHECK(xe_lent_pointer_settled(&lent));
  for (i = 0; i < 2; ++i) CHECK((lookers[i] = sthread_create(run_looker, NULL)) != NULL);
  for (i = 0; i < 20000; ++i) {
    int *const value = (int *)malloc(sizeof(*value));
    CHECK(value);
    *value = 1234;
    xe_lent_pointer_set(&lent, value);
    CHECK(xe_lent_pointer_own(&lent) == value);
    xe_lent_pointer_set(&lent, NULL);
    while (!xe_lent_pointer_settled(&lent)) give_way();
    *value = 0;
    free(value);
  }
  retro_atomic_store_release_int(&stop_looking, 1);
  for (i = 0; i < 2; ++i) sthread_join(lookers[i]);
}

int main(void) {
  test_mail();
  test_watch();
  test_lent();
  puts("PASS mail for threads, watches and lent pointers");
  return 0;
}
