/* Addresses of code for several threads to work through, each once, where the
 * work on one can find more. Whoever takes the last of what there is waits
 * for the others, who may add to it, and all are let go once nothing is left
 * and nobody is at work. No locks: a taker draws the number of a place, and
 * waits for that place alone. */
#ifndef XE_CORE_CODE_QUEUE_H
#define XE_CORE_CODE_QUEUE_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_atomic.h>
#include <retro_inline.h>
#include <rthreads/retro_eventcount.h>
#include <stdint.h>

typedef struct xe_code_queue {
  uint32_t low, words; /* the code's, and so the most there can be of them */
  retro_atomic_int_t *seen;   /* a bit for each word */
  retro_atomic_int_t *places; /* an address and 1, or 0 while there is none */
  retro_atomic_int_t added, taken;
  retro_atomic_int_t left; /* added and not yet done */
  retro_eventcount_t changed;
} xe_code_queue;

/* For addresses in [low, high). 0 without memory. The places are zeroes that
 * the system hands out as they are used. */
static INLINE int xe_code_queue_init(xe_code_queue *queue, uint32_t low,
    uint32_t high) {
  memset(queue, 0, sizeof(*queue));
  if ((low & 3) || high <= low || high - low < 4) return 0;
  queue->low = low;
  queue->words = (high - low) / 4;
  queue->seen = (retro_atomic_int_t *)calloc((queue->words + 31) / 32,
      sizeof(*queue->seen));
  queue->places = (retro_atomic_int_t *)calloc(queue->words,
      sizeof(*queue->places));
  if (!queue->seen || !queue->places ||
      !retro_eventcount_init(&queue->changed)) {
    free((void *)queue->seen);
    free((void *)queue->places);
    memset(queue, 0, sizeof(*queue));
    return 0;
  }
  return 1;
}

/* Once no thread uses it. Only of one that was made. */
static INLINE void xe_code_queue_free(xe_code_queue *queue) {
  if (!queue->words) return;
  retro_eventcount_free(&queue->changed);
  free((void *)queue->seen);
  free((void *)queue->places);
  memset(queue, 0, sizeof(*queue));
}

/* Before the threads start, or by one that has not yet said that it is done
 * with what it took. 0 for one there was already or that is no code's. */
static INLINE int xe_code_queue_add(xe_code_queue *queue, uint32_t address) {
  const uint32_t word = (address - queue->low) / 4;
  int bit, place;
  if ((address & 3) || address < queue->low || word >= queue->words) return 0;
  bit = (int)((uint32_t)1 << (word % 32));
  if ((retro_atomic_load_relaxed_int(&queue->seen[word / 32]) & bit) ||
      (retro_atomic_fetch_or_int(&queue->seen[word / 32], bit) & bit))
    return 0;
  retro_atomic_fetch_add_int(&queue->left, 1);
  place = retro_atomic_fetch_add_int(&queue->added, 1);
  retro_atomic_store_release_int(&queue->places[place], (int)(address | 1));
  retro_eventcount_notify(&queue->changed);
  return 1;
}

/* How many were added. */
static INLINE uint32_t xe_code_queue_count(xe_code_queue *queue) {
  return (uint32_t)retro_atomic_load_acquire_int(&queue->added);
}

/* One to work on, or 0 when there will be none. A thread takes no more after
 * that. */
static INLINE int xe_code_queue_take(xe_code_queue *queue, uint32_t *address) {
  const uint32_t place =
      (uint32_t)retro_atomic_fetch_add_int(&queue->taken, 1);
  if (place >= queue->words) return 0;
  for (;;) {
    int key;
    /* In this order: with nothing left, what was added is all in its place. */
    int none = !retro_atomic_load_acquire_int(&queue->left);
    int value = retro_atomic_load_acquire_int(&queue->places[place]);
    if (value) {
      *address = (uint32_t)value & ~1u;
      return 1;
    }
    if (none) return 0;
    key = retro_eventcount_prepare_wait(&queue->changed);
    none = !retro_atomic_load_acquire_int(&queue->left);
    value = retro_atomic_load_acquire_int(&queue->places[place]);
    if (value || none)
      retro_eventcount_cancel_wait(&queue->changed);
    else
      retro_eventcount_commit_wait(&queue->changed, key);
  }
}

/* With one it took, and with adding what that led to. */
static INLINE void xe_code_queue_done(xe_code_queue *queue) {
  if (retro_atomic_fetch_sub_int(&queue->left, 1) == 1)
    retro_eventcount_notify(&queue->changed);
}

#endif
