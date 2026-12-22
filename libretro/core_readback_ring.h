#ifndef XENIA_LIBRETRO_CORE_READBACK_RING_H_
#define XENIA_LIBRETRO_CORE_READBACK_RING_H_

#include <stdint.h>

#include <retro_inline.h>

/* Which of a few readback buffers to copy the next picture into and which
 * to show, so that nothing waits for the GPU: a picture is shown once its
 * copy is done, a frame or so after it was asked for, and where none has
 * finished since the last one shown the frontend keeps that one up.
 *
 * Copies are numbered by a timeline that only grows (a fence's values, a
 * submission count), from 1; @completed is how far the GPU has got. */

#define XE_READBACK_RING_SLOTS 3

typedef struct xe_readback_ring {
  uint64_t submitted[XE_READBACK_RING_SLOTS]; /* slot's last copy; 0: none */
  uint64_t shown;                             /* the copy last shown */
} xe_readback_ring;

static INLINE void xe_readback_ring_reset(xe_readback_ring *ring) {
  unsigned i;
  for (i = 0; i < XE_READBACK_RING_SLOTS; ++i) ring->submitted[i] = 0;
  ring->shown = 0;
}

/* No copy in flight: the buffers may be freed or remade. */
static INLINE int xe_readback_ring_idle(const xe_readback_ring *ring,
    uint64_t completed) {
  unsigned i;
  for (i = 0; i < XE_READBACK_RING_SLOTS; ++i)
    if (ring->submitted[i] > completed) return 0;
  return 1;
}

/* The slot holding the newest finished picture that has not been shown, or
 * -1. Showing it is xe_readback_ring_show. */
static INLINE int xe_readback_ring_newest(const xe_readback_ring *ring,
    uint64_t completed) {
  uint64_t best = ring->shown;
  int slot = -1;
  unsigned i;
  for (i = 0; i < XE_READBACK_RING_SLOTS; ++i)
    if (ring->submitted[i] > best && ring->submitted[i] <= completed) {
      best = ring->submitted[i];
      slot = (int)i;
    }
  return slot;
}

static INLINE void xe_readback_ring_show(xe_readback_ring *ring, int slot) {
  ring->shown = ring->submitted[slot];
}

/* A slot the GPU is not writing, the one with the oldest picture, or -1
 * while every slot's copy is in flight: no copy is made then. @keep is a
 * slot still being read, the one just shown, and is not handed out; -1 for
 * none. */
static INLINE int xe_readback_ring_writable(const xe_readback_ring *ring,
    uint64_t completed, int keep) {
  int slot = -1;
  unsigned i;
  for (i = 0; i < XE_READBACK_RING_SLOTS; ++i)
    if ((int)i != keep && ring->submitted[i] <= completed &&
        (slot < 0 || ring->submitted[i] < ring->submitted[slot]))
      slot = (int)i;
  return slot;
}

/* @slot's copy went to the GPU as @value of the timeline. */
static INLINE void xe_readback_ring_submit(xe_readback_ring *ring, int slot,
    uint64_t value) {
  ring->submitted[slot] = value;
}

#endif
