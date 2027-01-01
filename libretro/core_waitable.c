#include "core_waitable.h"

#include <features/features_cpu.h>
#include <retro_inline.h>
#include <rthreads/retro_eventcount.h>

/* The word: two flags, 32 bits of count and 30 of version. */
#define SLEEPS_ALONE ((uint64_t)1)  /* on the object's own eventcount */
#define SLEEPS_FOR_MANY ((uint64_t)2)
#define FLAGS ((uint64_t)3)
#define ONE ((uint64_t)4)
#define COUNT ((uint64_t)0xFFFFFFFFu << 2)
#define VERSION_ONE ((uint64_t)1 << 34)

typedef char xe_waitable_needs_a_64_bit_word[sizeof(void *) == 8 ? 1 : -1];

/* Objects share these by address. One that shares wakes the other's sleepers,
 * who look and sleep on. */
#define PLACES 64
typedef union place {
  retro_eventcount_t ec;
  char line[128];
} place;

static place places[PLACES];
static place many_place;
static int started;

void xe_waitables_start(void) {
  unsigned i;
  if (started) return;
  started = 1;
  for (i = 0; i < PLACES; ++i) retro_eventcount_init(&places[i].ec);
  retro_eventcount_init(&many_place.ec);
}

void xe_waitables_wake_all(void) {
  unsigned i;
  for (i = 0; i < PLACES; ++i) retro_eventcount_notify(&places[i].ec);
  retro_eventcount_notify(&many_place.ec);
}

static INLINE retro_eventcount_t *place_of(const xe_waitable *w) {
  uint64_t key = (uint64_t)(uintptr_t)w >> 3;
  return &places[(key ^ (key >> 6) ^ (key >> 13)) % PLACES].ec;
}

static INLINE uint64_t load(xe_waitable *w) {
  return (uint64_t)(uintptr_t)retro_atomic_load_acquire_ptr(&w->word);
}

static INLINE int swap(xe_waitable *w, uint64_t from, uint64_t to) {
  return retro_atomic_cas_ptr(&w->word, (void *)(uintptr_t)from,
      (void *)(uintptr_t)to);
}

/* After the step that took the flags out of the word. @place was worked out
 * before it: the object may be gone. */
static INLINE void wake(retro_eventcount_t *place, uint64_t flags) {
  if (flags & SLEEPS_ALONE) retro_eventcount_notify(place);
  if (flags & SLEEPS_FOR_MANY) retro_eventcount_notify(&many_place.ec);
}

static void init(xe_waitable *w, uint32_t count, uint32_t most, int manual) {
  retro_atomic_ptr_init(&w->word, (void *)(uintptr_t)(count * ONE));
  w->most = most;
  w->manual = manual;
}

void xe_waitable_init_event(xe_waitable *w, int manual, int signaled) {
  init(w, signaled ? 1 : 0, 1, manual);
}

void xe_waitable_init_semaphore(xe_waitable *w, uint32_t count,
    uint32_t most) {
  init(w, count, most, 0);
}

int xe_waitable_set(xe_waitable *w) {
  retro_eventcount_t *place = place_of(w);
  uint64_t old;
  /* Also when it is set already: what the caller did before belongs to the
   * wait that comes next. */
  do {
    old = load(w);
  } while (!swap(w, old, ((old & ~(COUNT | FLAGS)) | ONE) + VERSION_ONE));
  wake(place, old & FLAGS);
  return (old & FLAGS) != 0;
}

void xe_waitable_reset(xe_waitable *w) {
  uint64_t old;
  do {
    old = load(w);
  } while (!swap(w, old, (old & ~COUNT) + VERSION_ONE));
}

int xe_waitable_release(xe_waitable *w, uint32_t count, uint32_t *before) {
  retro_eventcount_t *place = place_of(w);
  uint64_t old;
  uint32_t have;
  do {
    old = load(w);
    have = (uint32_t)((old & COUNT) / ONE);
    if (have > w->most || count > w->most - have) return 0;
  } while (!swap(w, old, (old & ~FLAGS) + count * ONE + VERSION_ONE));
  if (before) *before = have;
  wake(place, old & FLAGS);
  return 1;
}

/* Takes one if there is one. *@after is the word then. */
static INLINE int take(xe_waitable *w, uint64_t *after) {
  uint64_t old;
  do {
    old = load(w);
    *after = old;
    if (!(old & COUNT)) return 0;
    if (w->manual) return 1;
    *after = old - ONE;
  } while (!swap(w, old, old - ONE));
  return 1;
}

int xe_waitable_ready(xe_waitable *w) {
  return (load(w) & COUNT) != 0;
}

int xe_waitable_try(xe_waitable *w) {
  uint64_t after;
  return take(w, &after);
}

/* Says in the word that someone sleeps for it. Zero when there is no need to:
 * there is something to take. */
static INLINE int announce(xe_waitable *w, uint64_t flag) {
  uint64_t old;
  do {
    old = load(w);
    if (old & COUNT) return 0;
  } while (!(old & flag) && !swap(w, old, old | flag));
  return 1;
}

/* Sleeps in the window that was opened before the announcement, until @until
 * or, when that is negative, for good. Zero, with the window closed, when it
 * is past that. */
static int sleep_until(retro_eventcount_t *place, int key, int64_t until) {
  int64_t left = 0;
  if (until >= 0) {
    left = until - (int64_t)cpu_features_get_time_usec();
    if (left <= 0) {
      retro_eventcount_cancel_wait(place);
      return 0;
    }
  }
  if (until >= 0) {
    retro_eventcount_commit_wait_timeout(place, key, left);
  } else {
    retro_eventcount_commit_wait(place, key);
  }
  return 1;
}

static int64_t time_after(int64_t timeout_ms) {
  /* Longer than a year is for good. */
  if (timeout_ms < 0 || timeout_ms > (int64_t)400 * 24 * 3600 * 1000)
    return -1;
  return (int64_t)cpu_features_get_time_usec() + timeout_ms * 1000;
}

/* Whether one waited, which is over by that. */
static INLINE int alerted(retro_atomic_int_t *alert) {
  return alert && retro_atomic_load_acquire_int(alert) &&
      retro_atomic_exchange_int(alert, 0);
}

int xe_waitable_wait(xe_waitable *w, int64_t timeout_ms,
    retro_atomic_int_t *alert) {
  retro_eventcount_t *place;
  int64_t until;
  if (xe_waitable_try(w)) return XE_WAIT_DONE;
  if (alerted(alert)) return XE_WAIT_ALERTED;
  if (!timeout_ms) return XE_WAIT_TIMEOUT;
  until = time_after(timeout_ms);
  place = place_of(w);
  for (;;) {
    int key = retro_eventcount_prepare_wait(place);
    /* Whoever alerts does so before it looks who sleeps. */
    if (alerted(alert)) {
      retro_eventcount_cancel_wait(place);
      return XE_WAIT_ALERTED;
    }
    if (!announce(w, SLEEPS_ALONE)) {
      retro_eventcount_cancel_wait(place);
    } else if (!sleep_until(place, key, until)) {
      return XE_WAIT_TIMEOUT;
    }
    if (xe_waitable_try(w)) return XE_WAIT_DONE;
  }
}

/* Takes back a take, unless the event was set or reset since, which then
 * holds. */
static void give_back(xe_waitable *w, uint64_t after) {
  retro_eventcount_t *place = place_of(w);
  uint64_t old;
  if (w->manual) return;
  do {
    old = load(w);
    if (w->most == 1 && ((old ^ after) & ~FLAGS)) return;
  } while (!swap(w, old, (old & ~FLAGS) + ONE));
  wake(place, old & FLAGS);
}

/* Takes one of each if every one has one at the same time. Else changes
 * nothing and returns zero, with *@missing one that has none. */
static int take_all(xe_waitable *const *list, unsigned count,
    unsigned *missing) {
  uint64_t after[XE_WAITABLE_MOST];
  unsigned i, taken;
  /* Mostly this is all it takes to know. */
  for (i = 0; i < count; ++i) {
    after[i] = load(list[i]);
    if (!(after[i] & COUNT)) {
      *missing = i;
      return 0;
    }
  }
  for (taken = 0; taken < count; ++taken) {
    if (list[taken]->manual) continue;
    if (!take(list[taken], &after[taken])) break;
  }
  *missing = taken;
  if (taken == count) {
    /* An event that stays set has to have been so through all of it. */
    for (i = 0; i < count; ++i) {
      if (list[i]->manual && ((load(list[i]) ^ after[i]) & ~FLAGS)) break;
    }
    if (i == count) return 1;
    *missing = i;
  }
  while (taken--) give_back(list[taken], after[taken]);
  return 0;
}

int xe_waitable_wait_many(xe_waitable *const *list, unsigned count, int all,
    int64_t timeout_ms, retro_atomic_int_t *alert, unsigned *index) {
  retro_eventcount_t *place = &many_place.ec;
  int64_t until = -2;
  unsigned i, j;
  int key = 0, open = 0;
  *index = 0;
  if (!count || count > XE_WAITABLE_MOST) return XE_WAIT_REFUSED;
  if (count == 1) return xe_waitable_wait(list[0], timeout_ms, alert);
  if (all) {
    for (i = 1; i < count; ++i)
      for (j = 0; j < i; ++j)
        if (list[i] == list[j]) return XE_WAIT_REFUSED;
  }
  for (;;) {
    int done = 0, asleep = 1;
    if (all) {
      done = take_all(list, count, &i);
      /* It has to be told of the one that was missing. The others are looked
       * at again then. */
      if (!done && open) asleep = announce(list[i], SLEEPS_FOR_MANY);
    } else {
      for (i = 0; i < count && !done; ++i) {
        done = xe_waitable_try(list[i]);
        if (done) *index = i;
      }
      for (i = 0; i < count && !done && open && asleep; ++i)
        asleep = announce(list[i], SLEEPS_FOR_MANY);
    }
    if (done || !asleep) {
      if (open) retro_eventcount_cancel_wait(place);
      open = 0;
      if (done) return XE_WAIT_DONE;
      continue;
    }
    if (alerted(alert)) {
      if (open) retro_eventcount_cancel_wait(place);
      return XE_WAIT_ALERTED;
    }
    if (!open) {
      /* Once more, with the window open: what is signalled from here on ends
       * the sleep. */
      if (!timeout_ms) return XE_WAIT_TIMEOUT;
      if (until == -2) until = time_after(timeout_ms);
      key = retro_eventcount_prepare_wait(place);
      open = 1;
      continue;
    }
    open = 0;
    if (!sleep_until(place, key, until)) return XE_WAIT_TIMEOUT;
  }
}
