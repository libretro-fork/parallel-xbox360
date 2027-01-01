/* Events and semaphores that are waited for alone, any of several and all of
 * several: nothing is lost, nothing is let through twice, nobody looks again
 * and again while he waits, and the object may go as soon as a wait is over. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <retro_atomic.h>
#include <retro_timers.h>
#include <rthreads/rthreads.h>

#include <rthreads/retro_eventcount.h>

/* The module itself, with its sleeps counted. */
static retro_atomic_int_t sleeps;
#define retro_eventcount_commit_wait(place, key) \
  (retro_atomic_fetch_add_int(&sleeps, 1), \
      (retro_eventcount_commit_wait)(place, key))
#include "libretro/core_waitable.c"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      fflush(stdout); \
      exit(1); \
    } \
  } while (0)

static int now_ms(void) { return (int)(cpu_features_get_time_usec() / 1000); }

static int wait_any(xe_waitable *const *list, unsigned count, int64_t ms) {
  unsigned index;
  int result = xe_waitable_wait_many(list, count, 0, ms, NULL, &index);
  return result == XE_WAIT_DONE ? (int)index : -result;
}
static int wait_all(xe_waitable *const *list, unsigned count, int64_t ms) {
  unsigned index;
  return xe_waitable_wait_many(list, count, 1, ms, NULL, &index);
}

static void test_alone(void) {
  xe_waitable a, b, s;
  xe_waitable *list[3], *many[XE_WAITABLE_MOST + 1];
  uint32_t before = 9;
  unsigned i;
  int start;
  xe_waitable_init_event(&a, 0, 1);
  CHECK(xe_waitable_wait(&a, 0, NULL) == XE_WAIT_DONE);
  CHECK(xe_waitable_wait(&a, 0, NULL) == XE_WAIT_TIMEOUT && !xe_waitable_try(&a));
  start = now_ms();
  CHECK(xe_waitable_wait(&a, 30, NULL) == XE_WAIT_TIMEOUT && now_ms() - start >= 29);
  xe_waitable_set(&a);
  xe_waitable_set(&a);
  CHECK(xe_waitable_wait(&a, -1, NULL) == XE_WAIT_DONE && !xe_waitable_try(&a));
  xe_waitable_set(&a);
  xe_waitable_reset(&a);
  CHECK(!xe_waitable_try(&a));
  xe_waitable_init_event(&b, 1, 0);
  xe_waitable_set(&b);
  CHECK(xe_waitable_try(&b) && xe_waitable_wait(&b, -1, NULL) == XE_WAIT_DONE);
  xe_waitable_reset(&b);
  CHECK(!xe_waitable_try(&b));
  xe_waitable_init_semaphore(&s, 1, 3);
  CHECK(!xe_waitable_release(&s, 3, &before) && before == 9);
  CHECK(xe_waitable_release(&s, 2, &before) && before == 1);
  CHECK(xe_waitable_try(&s) && xe_waitable_try(&s) && xe_waitable_try(&s) &&
      !xe_waitable_try(&s));
  xe_waitable_init_semaphore(&s, 0, 0xFFFFFFFFu);
  CHECK(xe_waitable_release(&s, 0xFFFFFFFFu, NULL) &&
      !xe_waitable_release(&s, 1, NULL) && xe_waitable_try(&s) &&
      xe_waitable_release(&s, 1, &before) && before == 0xFFFFFFFEu);

  /* The first of those there are, and only that one is changed. */
  xe_waitable_init_semaphore(&s, 2, 2);
  list[0] = &a;
  list[1] = &s;
  list[2] = &b;
  xe_waitable_set(&b);
  CHECK(wait_any(list, 3, -1) == 1 && wait_any(list, 3, 0) == 1);
  CHECK(wait_any(list, 3, 0) == 2 && wait_any(list, 3, -1) == 2);
  xe_waitable_reset(&b);
  start = now_ms();
  CHECK(wait_any(list, 3, 30) == -XE_WAIT_TIMEOUT && now_ms() - start >= 29);
  /* All or none: what is there stays while one is missing. */
  xe_waitable_set(&a);
  xe_waitable_set(&b);
  CHECK(wait_all(list, 3, 0) == XE_WAIT_TIMEOUT);
  CHECK(wait_all(list, 3, 20) == XE_WAIT_TIMEOUT);
  CHECK(xe_waitable_release(&s, 1, NULL) && wait_all(list, 3, -1) == XE_WAIT_DONE);
  CHECK(!xe_waitable_try(&a) && !xe_waitable_try(&s) && xe_waitable_try(&b));
  list[2] = &a;
  xe_waitable_set(&a);
  CHECK(wait_all(list, 3, 0) == XE_WAIT_REFUSED && wait_any(list, 3, 0) == 0);
  for (i = 0; i <= XE_WAITABLE_MOST; ++i) many[i] = &b;
  CHECK(wait_any(many, XE_WAITABLE_MOST, 0) == 0);
  CHECK(wait_any(many, XE_WAITABLE_MOST + 1, 0) == -XE_WAIT_REFUSED &&
      wait_any(many, 0, 0) == -XE_WAIT_REFUSED);
}

/* ---- Two that take turns, each with an event of the other's. */
#define TURNS 20000
typedef struct pair {
  xe_waitable ping, pong, never;
  int many;
  unsigned plain; /* written by whoever's turn it is, and by no other */
} pair;
static void turn(pair *p, xe_waitable *w) {
  xe_waitable *list[2];
  if (!p->many) {
    CHECK(xe_waitable_wait(w, -1, NULL) == XE_WAIT_DONE);
    return;
  }
  list[0] = &p->never;
  list[1] = w;
  CHECK(wait_any(list, 2, -1) == 1);
}
static void answer(void *opaque) {
  pair *p = (pair *)opaque;
  unsigned i;
  for (i = 0; i < TURNS; ++i) {
    turn(p, &p->ping);
    CHECK(p->plain == 2 * i + 1);
    ++p->plain;
    xe_waitable_set(&p->pong);
  }
}
static void test_turns(int many) {
  pair p;
  unsigned i;
  sthread_t *thread;
  memset(&p, 0, sizeof(p));
  p.many = many;
  xe_waitable_init_event(&p.ping, 0, 0);
  xe_waitable_init_event(&p.pong, 0, 0);
  xe_waitable_init_event(&p.never, 1, 0);
  thread = sthread_create(answer, &p);
  CHECK(thread);
  for (i = 0; i < TURNS; ++i) {
    ++p.plain;
    xe_waitable_set(&p.ping);
    turn(&p, &p.pong);
    CHECK(p.plain == 2 * i + 2);
  }
  sthread_join(thread);
}

/* ---- As many come through as were released, whichever way they wait. */
#define PIECES 30000
typedef struct crowd {
  xe_waitable s[2], stop;
  retro_atomic_int_t taken, releasing;
} crowd;
static void taker(void *opaque) {
  crowd *c = (crowd *)opaque;
  xe_waitable *list[3];
  int which;
  list[0] = &c->s[0];
  list[1] = &c->s[1];
  list[2] = &c->stop;
  while ((which = wait_any(list, 3, -1)) != 2) {
    CHECK(which == 0 || which == 1);
    retro_atomic_fetch_add_int(&c->taken, 1);
  }
}
static void lone_taker(void *opaque) {
  crowd *c = (crowd *)opaque;
  for (;;) {
    if (xe_waitable_wait(&c->s[0], 5, NULL) == XE_WAIT_DONE)
      retro_atomic_fetch_add_int(&c->taken, 1);
    else if (xe_waitable_try(&c->stop))
      return;
  }
}
static void releaser(void *opaque) {
  crowd *c = (crowd *)opaque;
  int i;
  while ((i = retro_atomic_fetch_sub_int(&c->releasing, 1)) > 0)
    CHECK(xe_waitable_release(&c->s[i & 1], 1, NULL));
}
static void test_crowd(void) {
  crowd c;
  sthread_t *takers[4], *releasers[2];
  int i;
  xe_waitable_init_semaphore(&c.s[0], 0, PIECES);
  xe_waitable_init_semaphore(&c.s[1], 0, PIECES);
  xe_waitable_init_event(&c.stop, 1, 0);
  retro_atomic_int_init(&c.taken, 0);
  retro_atomic_int_init(&c.releasing, PIECES);
  for (i = 0; i < 4; ++i) {
    takers[i] = sthread_create(i == 3 ? lone_taker : taker, &c);
    CHECK(takers[i]);
  }
  for (i = 0; i < 2; ++i) {
    releasers[i] = sthread_create(releaser, &c);
    CHECK(releasers[i]);
  }
  for (i = 0; i < 2; ++i) sthread_join(releasers[i]);
  for (i = 0; i < 20000 && retro_atomic_load_acquire_int(&c.taken) < PIECES; ++i)
    retro_sleep(1);
  xe_waitable_set(&c.stop);
  for (i = 0; i < 4; ++i) sthread_join(takers[i]);
  CHECK(retro_atomic_load_acquire_int(&c.taken) == PIECES);
}

/* ---- Around a table, each needs the fork on either side at once. Nobody
 * gets one that another has, and nobody is left hungry. */
#define PLACES_AT_TABLE 4
#define MEALS 3000
typedef struct table {
  xe_waitable fork[PLACES_AT_TABLE];
  unsigned holder[PLACES_AT_TABLE];
  xe_waitable open;
} table;
typedef struct guest {
  table *t;
  unsigned seat;
  sthread_t *thread;
} guest;
static void eat(void *opaque) {
  guest *g = (guest *)opaque;
  unsigned left = g->seat, right = (g->seat + 1) % PLACES_AT_TABLE, i;
  xe_waitable *list[3];
  list[0] = &g->t->fork[left];
  list[1] = &g->t->open;
  list[2] = &g->t->fork[right];
  for (i = 0; i < MEALS; ++i) {
    CHECK(wait_all(list, 3, -1) == XE_WAIT_DONE);
    CHECK(!g->t->holder[left] && !g->t->holder[right]);
    g->t->holder[left] = g->t->holder[right] = g->seat + 1;
    CHECK(g->t->holder[left] == g->seat + 1);
    g->t->holder[left] = g->t->holder[right] = 0;
    if (i & 1) {
      xe_waitable_set(&g->t->fork[left]);
      xe_waitable_set(&g->t->fork[right]);
    } else {
      CHECK(xe_waitable_release(&g->t->fork[right], 1, NULL));
      CHECK(xe_waitable_release(&g->t->fork[left], 1, NULL));
    }
  }
}
static void test_table(void) {
  table t;
  guest g[PLACES_AT_TABLE];
  unsigned i;
  memset(&t, 0, sizeof(t));
  xe_waitable_init_event(&t.open, 1, 0);
  for (i = 0; i < PLACES_AT_TABLE; ++i)
    xe_waitable_init_event(&t.fork[i], 0, 1);
  for (i = 0; i < PLACES_AT_TABLE; ++i) {
    g[i].t = &t;
    g[i].seat = i;
    g[i].thread = sthread_create(eat, &g[i]);
    CHECK(g[i].thread);
  }
  xe_waitable_set(&t.open);
  for (i = 0; i < PLACES_AT_TABLE; ++i) sthread_join(g[i].thread);
  for (i = 0; i < PLACES_AT_TABLE; ++i)
    CHECK(xe_waitable_try(&t.fork[i]) && !xe_waitable_try(&t.fork[i]));
}

/* ---- An event that is freed by whoever waited, at once. */
static void set_it(void *opaque) { xe_waitable_set((xe_waitable *)opaque); }
static void test_freed(void) {
  int i;
  for (i = 0; i < 3000; ++i) {
    xe_waitable *w = (xe_waitable *)malloc(sizeof(*w));
    sthread_t *thread;
    CHECK(w);
    xe_waitable_init_event(w, i & 1, 0);
    thread = sthread_create(set_it, w);
    CHECK(thread);
    if (i % 3) {
      CHECK(xe_waitable_wait(w, -1, NULL) == XE_WAIT_DONE);
    } else {
      while (!xe_waitable_try(w)) {
      }
    }
    memset(w, 0x5A, sizeof(*w));
    free(w);
    sthread_join(thread);
  }
}

/* ---- Who waits sleeps, and is not up every millisecond to look. */
typedef struct idler {
  xe_waitable a, b;
  retro_atomic_int_t done;
  int all, alone;
} idler;
static void idle(void *opaque) {
  idler *w = (idler *)opaque;
  xe_waitable *list[2];
  list[0] = &w->a;
  list[1] = &w->b;
  if (w->alone) CHECK(xe_waitable_wait(&w->a, -1, NULL) == XE_WAIT_DONE);
  else if (w->all) CHECK(wait_all(list, 2, -1) == XE_WAIT_DONE);
  else CHECK(wait_any(list, 2, -1) == 1);
  retro_atomic_store_release_int(&w->done, 1);
}
static void test_sleep(void) {
  int kind;
  for (kind = 0; kind < 3; ++kind) {
    idler w;
    sthread_t *thread;
    int before;
    xe_waitable_init_event(&w.a, 0, 0);
    xe_waitable_init_event(&w.b, 0, 0);
    retro_atomic_int_init(&w.done, 0);
    w.alone = kind == 0;
    w.all = kind == 2;
    before = retro_atomic_load_acquire_int(&sleeps);
    thread = sthread_create(idle, &w);
    CHECK(thread);
    retro_sleep(200);
    if (kind == 2) {
      xe_waitable_set(&w.a);
      retro_sleep(20);
    }
    CHECK(!retro_atomic_load_acquire_int(&w.done));
    CHECK(retro_atomic_load_acquire_int(&sleeps) - before <= 6);
    xe_waitables_wake_all();
    retro_sleep(20);
    CHECK(!retro_atomic_load_acquire_int(&w.done));
    xe_waitable_set(kind ? &w.b : &w.a);
    sthread_join(thread);
  }
}

/* ---- An alert ends a wait that is not over, once, and no other. */
typedef struct alerted_one {
  xe_waitable a, b;
  retro_atomic_int_t alert, there;
  int kind, result;
} alerted_one;
static int wait_kind(alerted_one *w, int64_t ms) {
  xe_waitable *list[2];
  unsigned index;
  list[0] = &w->a;
  list[1] = &w->b;
  if (!w->kind) return xe_waitable_wait(&w->a, ms, &w->alert);
  return xe_waitable_wait_many(list, 2, w->kind == 2, ms, &w->alert, &index);
}
static void be_alerted(void *opaque) {
  alerted_one *w = (alerted_one *)opaque;
  retro_atomic_store_release_int(&w->there, 1);
  w->result = wait_kind(w, -1);
}
static void test_alert(void) {
  int i;
  for (i = 0; i < 3000; ++i) {
    alerted_one w;
    sthread_t *thread;
    w.kind = i % 3;
    w.result = -1;
    xe_waitable_init_event(&w.a, 0, 0);
    xe_waitable_init_event(&w.b, 0, 0);
    retro_atomic_int_init(&w.alert, 0);
    retro_atomic_int_init(&w.there, 0);
    if (i < 3) {
      CHECK(wait_kind(&w, 0) == XE_WAIT_TIMEOUT);
      /* One from before the wait counts, but not more than a signal. */
      (void)retro_atomic_exchange_int(&w.alert, 1);
      xe_waitable_set(&w.a);
      xe_waitable_set(&w.b);
      CHECK(wait_kind(&w, 0) == XE_WAIT_DONE);
      xe_waitable_reset(&w.a);
      xe_waitable_reset(&w.b);
      CHECK(wait_kind(&w, i ? -1 : 0) == XE_WAIT_ALERTED);
      CHECK(wait_kind(&w, 1) == XE_WAIT_TIMEOUT);
    }
    thread = sthread_create(be_alerted, &w);
    CHECK(thread);
    while (i % 4 < 2 && !retro_atomic_load_acquire_int(&w.there)) {
    }
    if (i % 100 == 7) retro_sleep(1);
    (void)retro_atomic_exchange_int(&w.alert, 1);
    xe_waitables_wake_all();
    sthread_join(thread);
    CHECK(w.result == XE_WAIT_ALERTED);
    CHECK(!retro_atomic_load_acquire_int(&w.alert));
  }
}

/* A look at one changes nothing. */
static void test_ready(void) {
  xe_waitable w;
  int i;
  for (i = 0; i < 2; ++i) {
    xe_waitable_init_event(&w, i, 0);
    CHECK(!xe_waitable_ready(&w));
    xe_waitable_set(&w);
    CHECK(xe_waitable_ready(&w) && xe_waitable_ready(&w));
    CHECK(xe_waitable_try(&w));
    CHECK(xe_waitable_ready(&w) == i);
    xe_waitable_reset(&w);
    CHECK(!xe_waitable_ready(&w));
  }
  xe_waitable_init_semaphore(&w, 1, 2);
  CHECK(xe_waitable_ready(&w) && xe_waitable_try(&w));
  CHECK(!xe_waitable_ready(&w) && !xe_waitable_try(&w));
}

int main(void) {
  xe_waitables_start();
  test_ready();
  test_alone();
  test_turns(0);
  test_turns(1);
  test_crowd();
  test_table();
  test_freed();
  test_sleep();
  test_alert();
  puts("PASS: events and semaphores, alone, any and all, turns, crowds, "
      "freed at once, asleep and alerted");
  return 0;
}
