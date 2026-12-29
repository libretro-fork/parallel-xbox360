/* Calls for a few workers that may each be held up by one: any thread posts,
 * any worker takes, in the order they came. A bounded ring in which each place
 * says whose turn it is, without a lock. A worker with nothing to do says so
 * and sleeps on something of its own, and who posts wakes one of those. */
#ifndef XE_CORE_CALL_RING_H
#define XE_CORE_CALL_RING_H

#include <stddef.h>

#include <retro_atomic.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_CALL_RING_SIZE 256u /* a power of two */

typedef struct xe_call_ring {
  struct {
    retro_atomic_int_t turn;
    void *call;
  } places[XE_CALL_RING_SIZE];
  retro_atomic_int_t posted, taken;
  retro_atomic_int_t idle; /* a bit for each worker that sleeps */
} xe_call_ring;

static INLINE void xe_call_ring_init(xe_call_ring *ring) {
  unsigned i;
  for (i = 0; i < XE_CALL_RING_SIZE; ++i) {
    retro_atomic_int_init(&ring->places[i].turn, (int)i);
    ring->places[i].call = NULL;
  }
  retro_atomic_int_init(&ring->posted, 0);
  retro_atomic_int_init(&ring->taken, 0);
  retro_atomic_int_init(&ring->idle, 0);
}

/* 0 when it is full. */
static INLINE int xe_call_ring_post(xe_call_ring *ring, void *call) {
  uint32_t at = (uint32_t)retro_atomic_load_relaxed_int(&ring->posted);
  for (;;) {
    const uint32_t i = at % XE_CALL_RING_SIZE;
    const uint32_t turn =
        (uint32_t)retro_atomic_load_acquire_int(&ring->places[i].turn);
    if (turn == at) {
      if (retro_atomic_cas_int(&ring->posted, (int)at, (int)(at + 1))) {
        ring->places[i].call = call;
        retro_atomic_store_release_int(&ring->places[i].turn, (int)(at + 1));
        return 1;
      }
    } else if ((int32_t)(turn - at) < 0) {
      return 0;
    }
    at = (uint32_t)retro_atomic_load_relaxed_int(&ring->posted);
  }
}

/* Null when there is none. */
static INLINE void *xe_call_ring_take(xe_call_ring *ring) {
  uint32_t at = (uint32_t)retro_atomic_load_relaxed_int(&ring->taken);
  for (;;) {
    const uint32_t i = at % XE_CALL_RING_SIZE;
    const uint32_t turn =
        (uint32_t)retro_atomic_load_acquire_int(&ring->places[i].turn);
    if (turn == at + 1) {
      if (retro_atomic_cas_int(&ring->taken, (int)at, (int)(at + 1))) {
        void *const call = ring->places[i].call;
        retro_atomic_store_release_int(&ring->places[i].turn,
            (int)(at + XE_CALL_RING_SIZE));
        return call;
      }
    } else if ((int32_t)(turn - (at + 1)) < 0) {
      return NULL;
    }
    at = (uint32_t)retro_atomic_load_relaxed_int(&ring->taken);
  }
}

/* A worker found none and is going to sleep. It has to look once more after
 * this: one that was posted before it is there to take, and who posts later
 * sees that it sleeps. */
static INLINE void xe_call_ring_sleep(xe_call_ring *ring, unsigned worker) {
  retro_atomic_fetch_or_int(&ring->idle, 1 << worker);
}

/* It is awake. 0 if it was woken: where it had found a call by itself, that was
 * for another one, which some other worker has to be woken for. */
static INLINE int xe_call_ring_stay(xe_call_ring *ring, unsigned worker) {
  return (retro_atomic_fetch_and_int(&ring->idle, ~(1 << worker)) >> worker) &
      1;
}

/* After a post: the worker to wake for it, or -1 with all of them at work. */
static INLINE int xe_call_ring_wake(xe_call_ring *ring) {
  /* Read by writing, to be in one order with a worker's going to sleep. */
  int idle = retro_atomic_fetch_or_int(&ring->idle, 0);
  while (idle) {
    int worker = 0;
    while (!((idle >> worker) & 1)) ++worker;
    if (retro_atomic_fetch_and_int(&ring->idle, ~(1 << worker)) &
        (1 << worker))
      return worker;
    idle = retro_atomic_fetch_or_int(&ring->idle, 0);
  }
  return -1;
}

#endif
