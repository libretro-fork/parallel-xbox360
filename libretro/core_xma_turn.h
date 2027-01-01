/* Whose an XMA context is: the decoder's while it decodes, and the title's for
 * as long as it takes to clear it. A kick is part of the same word, so one that
 * the title takes back is either not decoded or waited for. */
#ifndef XE_CORE_XMA_TURN_H
#define XE_CORE_XMA_TURN_H

#include <retro_atomic.h>
#include <retro_inline.h>
#include <rthreads/retro_eventcount.h>

#define XE_XMA_KICKED 1
#define XE_XMA_DECODES 2
#define XE_XMA_CLEARS 4

typedef struct xe_xma_turn {
  retro_atomic_int_t state;
  retro_eventcount_t idle;
} xe_xma_turn;

static INLINE int xe_xma_turn_init(xe_xma_turn *turn) {
  retro_atomic_int_init(&turn->state, 0);
  return retro_eventcount_init(&turn->idle) != 0;
}

static INLINE void xe_xma_turn_free(xe_xma_turn *turn) {
  retro_eventcount_free(&turn->idle);
}

static INLINE int xe_xma_turn_is(const xe_xma_turn *turn, int what) {
  return (retro_atomic_load_acquire_int(&turn->state) & what) != 0;
}

static INLINE void xe_xma_turn_kick(xe_xma_turn *turn) {
  retro_atomic_fetch_or_int(&turn->state, XE_XMA_KICKED);
}

/* What is decoded already goes on. */
static INLINE void xe_xma_turn_take_kick(xe_xma_turn *turn) {
  retro_atomic_fetch_and_int(&turn->state, ~XE_XMA_KICKED);
}

/* The decoder's, which never waits: 1 with the kick taken, until
 * xe_xma_turn_end; 0 if there is none; -1 if it is to look again. */
static INLINE int xe_xma_turn_decode(xe_xma_turn *turn) {
  for (;;) {
    const int now = retro_atomic_load_acquire_int(&turn->state);
    if (!(now & XE_XMA_KICKED)) return 0;
    if (now & (XE_XMA_DECODES | XE_XMA_CLEARS)) return -1;
    if (retro_atomic_cas_int(&turn->state, now, XE_XMA_DECODES)) return 1;
  }
}

/* The title's. Once there is nothing decoded, until xe_xma_turn_end. */
static INLINE void xe_xma_turn_clear(xe_xma_turn *turn) {
  for (;;) {
    int now = retro_atomic_load_acquire_int(&turn->state);
    int key;
    if (!(now & (XE_XMA_DECODES | XE_XMA_CLEARS))) {
      if (retro_atomic_cas_int(&turn->state, now, now | XE_XMA_CLEARS)) return;
      continue;
    }
    key = retro_eventcount_prepare_wait(&turn->idle);
    now = retro_atomic_load_acquire_int(&turn->state);
    if (now & (XE_XMA_DECODES | XE_XMA_CLEARS))
      retro_eventcount_commit_wait(&turn->idle, key);
    else
      retro_eventcount_cancel_wait(&turn->idle);
  }
}

static INLINE void xe_xma_turn_end(xe_xma_turn *turn, int what) {
  retro_atomic_fetch_and_int(&turn->state, ~what);
  retro_eventcount_notify(&turn->idle);
}

/* Until what is decoded now is done. What is kicked since is not waited for. */
static INLINE void xe_xma_turn_wait(xe_xma_turn *turn) {
  while (xe_xma_turn_is(turn, XE_XMA_DECODES)) {
    const int key = retro_eventcount_prepare_wait(&turn->idle);
    if (xe_xma_turn_is(turn, XE_XMA_DECODES))
      retro_eventcount_commit_wait(&turn->idle, key);
    else
      retro_eventcount_cancel_wait(&turn->idle);
  }
}

#endif
