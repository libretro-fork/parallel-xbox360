/* Calls that run one after another, in the order they came, on whatever thread
 * brings the first of them. Nobody waits for his turn: who finds the lane busy
 * leaves his call in it and goes. */
#ifndef XE_CORE_CALL_LANE_H
#define XE_CORE_CALL_LANE_H

#include <queues/mpsc_stack.h>
#include <retro_atomic.h>
#include <retro_inline.h>

typedef struct xe_call_lane {
  mpsc_stack_t added;
  mpsc_stack_node_t *ready; /* of who runs it, the oldest first */
  retro_atomic_int_t count;
} xe_call_lane;

static INLINE void xe_call_lane_init(xe_call_lane *lane) {
  mpsc_stack_init(&lane->added);
  lane->ready = NULL;
  retro_atomic_int_init(&lane->count, 0);
}

/* Nonzero if the lane was empty: the caller has to see to it that it is run,
 * with xe_call_lane_first and xe_call_lane_done until that returns 0. */
static INLINE int xe_call_lane_add(xe_call_lane *lane,
    mpsc_stack_node_t *call) {
  mpsc_stack_push(&lane->added, call);
  return retro_atomic_fetch_add_int(&lane->count, 1) == 0;
}

/* The next to run, which is out of the lane's hands with that. There is one. */
static INLINE mpsc_stack_node_t *xe_call_lane_first(xe_call_lane *lane) {
  mpsc_stack_node_t *call = lane->ready;
  if (!call) call = mpsc_stack_reverse(mpsc_stack_drain(&lane->added));
  lane->ready = call->next;
  return call;
}

/* After each. 0 if that was the last: the lane is somebody else's from there. */
static INLINE int xe_call_lane_done(xe_call_lane *lane) {
  return retro_atomic_fetch_sub_int(&lane->count, 1) != 1;
}

#endif
