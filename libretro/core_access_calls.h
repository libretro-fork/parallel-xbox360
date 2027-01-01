/* Who is called when guest memory is accessed. Calls are made on any thread,
 * from a fault too, and without a lock. Who leaves waits for the calls that are
 * under way, and nobody else ever waits. */
#ifndef XE_CORE_ACCESS_CALLS_H
#define XE_CORE_ACCESS_CALLS_H

#include <stddef.h>

#include <retro_atomic.h>
#include <retro_inline.h>
#include <rthreads/retro_eventcount.h>

#define XE_ACCESS_CALLS 8

typedef struct xe_access_call {
  void (*callback)(void); /* of the user's own type */
  void *context;
} xe_access_call;

typedef struct xe_access_calls {
  xe_access_call calls[XE_ACCESS_CALLS];
  retro_atomic_int_t taken; /* a bit for each, from before it is filled in */
  retro_atomic_int_t live;  /* and from then until it leaves */
  retro_atomic_int_t users;
  retro_atomic_int_t leaving;
  retro_eventcount_t left;
} xe_access_calls;

static INLINE int xe_access_calls_init(xe_access_calls *c) {
  retro_atomic_int_init(&c->taken, 0);
  retro_atomic_int_init(&c->live, 0);
  retro_atomic_int_init(&c->users, 0);
  retro_atomic_int_init(&c->leaving, 0);
  return retro_eventcount_init(&c->left) != 0;
}

static INLINE void xe_access_calls_free(xe_access_calls *c) {
  retro_eventcount_free(&c->left);
}

/* Null without room for it. */
static INLINE xe_access_call *xe_access_calls_add(xe_access_calls *c,
    void (*callback)(void), void *context) {
  int i;
  for (i = 0; i < XE_ACCESS_CALLS; ++i) {
    const int bit = 1 << i;
    if (retro_atomic_fetch_or_int(&c->taken, bit) & bit) continue;
    c->calls[i].callback = callback;
    c->calls[i].context = context;
    retro_atomic_fetch_or_int(&c->live, bit);
    return &c->calls[i];
  }
  return NULL;
}

/* Those to call, as bits, until they are given back with the next. */
static INLINE int xe_access_calls_borrow(xe_access_calls *c) {
  retro_atomic_fetch_add_int(&c->users, 1);
  retro_atomic_thread_fence_seq_cst();
  return retro_atomic_load_acquire_int(&c->live);
}

static INLINE void xe_access_calls_return(xe_access_calls *c) {
  const int last = retro_atomic_fetch_sub_int(&c->users, 1) == 1;
  retro_atomic_thread_fence_seq_cst();
  if (last && retro_atomic_load_acquire_int(&c->leaving))
    retro_eventcount_notify(&c->left);
}

/* The next of them, in the order of their places, or null. */
static INLINE const xe_access_call *xe_access_calls_next(
    const xe_access_calls *c, int *live) {
  int i;
  for (i = 0; i < XE_ACCESS_CALLS; ++i) {
    if (!(*live & 1 << i)) continue;
    *live &= ~(1 << i);
    return &c->calls[i];
  }
  return NULL;
}

/* It is not called any more, nor being called. Not from a call, and without
 * any lock that a call can need. */
static INLINE void xe_access_calls_remove(xe_access_calls *c,
    xe_access_call *call) {
  const int bit = 1 << (int)(call - c->calls);
  retro_atomic_fetch_and_int(&c->live, ~bit);
  retro_atomic_fetch_add_int(&c->leaving, 1);
  retro_atomic_thread_fence_seq_cst();
  while (retro_atomic_load_acquire_int(&c->users)) {
    const int key = retro_eventcount_prepare_wait(&c->left);
    if (retro_atomic_load_acquire_int(&c->users))
      retro_eventcount_commit_wait(&c->left, key);
    else
      retro_eventcount_cancel_wait(&c->left);
  }
  retro_atomic_fetch_sub_int(&c->leaving, 1);
  retro_atomic_fetch_and_int(&c->taken, ~bit);
}

#endif
