/* Who waits for a thing that lets one through at a time, in the order they
 * came. Changes are made under a lock of the caller's. Whether it is a waiter's
 * turn is asked without one. */
#ifndef XE_CORE_WAITER_QUEUE_H
#define XE_CORE_WAITER_QUEUE_H

#include <retro_atomic.h>
#include <retro_inline.h>

#include "core_fifo.h"

typedef struct xe_waiter_queue {
  xe_fifo waiters;
  retro_atomic_ptr_t first; /* or null */
} xe_waiter_queue;

static INLINE void xe_waiter_queue_init(xe_waiter_queue *queue) {
  xe_fifo_init(&queue->waiters, sizeof(void *));
  retro_atomic_ptr_init(&queue->first, NULL);
}

static INLINE void xe_waiter_queue_free(xe_waiter_queue *queue) {
  xe_fifo_free(&queue->waiters);
}

static INLINE void xe_waiter_queue_changed(xe_waiter_queue *queue) {
  retro_atomic_store_release_ptr(&queue->first, queue->waiters.count
      ? *(void **)xe_fifo_at(&queue->waiters, 0) : NULL);
}

/* Once, however often it is added. */
static INLINE void xe_waiter_queue_add(xe_waiter_queue *queue, void *waiter) {
  if (xe_fifo_find(&queue->waiters, &waiter, sizeof(waiter)) !=
      queue->waiters.count) return;
  xe_fifo_push(&queue->waiters, &waiter);
  xe_waiter_queue_changed(queue);
}

/* Nonzero if there is someone left. */
static INLINE int xe_waiter_queue_remove(xe_waiter_queue *queue,
    void *waiter) {
  xe_fifo_remove(&queue->waiters,
      xe_fifo_find(&queue->waiters, &waiter, sizeof(waiter)));
  xe_waiter_queue_changed(queue);
  return queue->waiters.count != 0;
}

static INLINE void *xe_waiter_queue_first(xe_waiter_queue *queue) {
  return retro_atomic_load_acquire_ptr(&queue->first);
}

/* Whether @waiter is the first, or nobody is. */
static INLINE int xe_waiter_queue_may_pass(xe_waiter_queue *queue,
    const void *waiter) {
  const void *const first = xe_waiter_queue_first(queue);
  return !first || first == waiter;
}

#endif
