/* Handles the GPU is not done with: each until a submission has completed,
 * then to be destroyed or used again. The oldest is in front. One is given out
 * no sooner than those put in before it, so a submission that is lower than
 * the one before it only waits a little longer.
 *
 * One thread uses a queue. It has room for as many as it is made for, and
 * takes more memory only if there are more on the way than that. */
#ifndef XE_CORE_SUBMITTED_H
#define XE_CORE_SUBMITTED_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

typedef struct xe_submitted {
  uint64_t submission;
  uint64_t handle;
  uint64_t extra; /* the user's: a second handle, or what kind it is */
} xe_submitted;

/* Zeroes are an empty one without memory yet. */
typedef struct xe_submitted_queue {
  xe_submitted *entries;
  uint32_t capacity; /* a power of two */
  uint32_t first;    /* counts on past it */
  uint32_t count;
} xe_submitted_queue;

/* Room for @count more, so that as many puts cannot fail. */
static INLINE bool xe_submitted_reserve(xe_submitted_queue *queue,
    uint32_t count) {
  xe_submitted *entries;
  uint32_t capacity = queue->capacity ? queue->capacity : 16, i;
  if (count <= queue->capacity - queue->count) return true;
  if (count > 0x40000000u - queue->count) return false;
  while (capacity < queue->count + count) capacity *= 2;
  entries = (xe_submitted *)malloc((size_t)capacity * sizeof(*entries));
  if (!entries) return false;
  for (i = 0; i < queue->count; ++i)
    entries[i] = queue->entries[(queue->first + i) & (queue->capacity - 1)];
  free(queue->entries);
  queue->entries = entries;
  queue->capacity = capacity;
  queue->first = 0;
  return true;
}

/* False without memory for it: it is still the caller's. */
static INLINE bool xe_submitted_put(xe_submitted_queue *queue,
    uint64_t submission, uint64_t handle, uint64_t extra) {
  xe_submitted *entry;
  if (!xe_submitted_reserve(queue, 1)) return false;
  entry = &queue->entries[(queue->first + queue->count++) &
      (queue->capacity - 1)];
  entry->submission = submission;
  entry->handle = handle;
  entry->extra = extra;
  return true;
}

/* The @index-th from the front, one that is there. */
static INLINE const xe_submitted *xe_submitted_at(
    const xe_submitted_queue *queue, uint32_t index) {
  return &queue->entries[(queue->first + index) & (queue->capacity - 1)];
}

/* The front one if its submission is @completed or before. */
static INLINE bool xe_submitted_take(xe_submitted_queue *queue,
    uint64_t completed, xe_submitted *entry) {
  if (!queue->count) return false;
  *entry = *xe_submitted_at(queue, 0);
  if (entry->submission > completed) return false;
  ++queue->first;
  --queue->count;
  return true;
}

/* After all were taken. */
static INLINE void xe_submitted_free(xe_submitted_queue *queue) {
  free(queue->entries);
  memset(queue, 0, sizeof(*queue));
}

#endif
