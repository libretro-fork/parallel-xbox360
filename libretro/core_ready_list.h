/* The threads of a processor that can run, by priority, and the lists of those
 * that cannot. A link is part of what is listed and is in one list at a time.
 * Everything takes the same time however long a list is. No locking, but for
 * the summary, which any thread may look at. */
#ifndef XE_CORE_READY_LIST_H
#define XE_CORE_READY_LIST_H

#include <stddef.h>

#include <retro_atomic.h>
#include <retro_inline.h>
#include <stdint.h>

typedef struct xe_ready_link {
  struct xe_ready_link *next, *previous;
  void *item; /* what it is part of */
} xe_ready_link;

/* Zeroes are an empty one. */
typedef struct xe_ready_list {
  xe_ready_link *first, *last;
} xe_ready_list;

static INLINE void xe_ready_list_append(xe_ready_list *list,
    xe_ready_link *link) {
  link->next = NULL;
  link->previous = list->last;
  if (list->last) list->last->next = link;
  else list->first = link;
  list->last = link;
}

static INLINE void xe_ready_list_prepend(xe_ready_list *list,
    xe_ready_link *link) {
  link->previous = NULL;
  link->next = list->first;
  if (list->first) list->first->previous = link;
  else list->last = link;
  list->first = link;
}

/* Only one that is in it. */
static INLINE void xe_ready_list_remove(xe_ready_list *list,
    xe_ready_link *link) {
  if (link->previous) link->previous->next = link->next;
  else list->first = link->next;
  if (link->next) link->next->previous = link->previous;
  else list->last = link->previous;
  link->next = link->previous = NULL;
}

/* Moves all of |from| to the end of |list|. */
static INLINE void xe_ready_list_take(xe_ready_list *list,
    xe_ready_list *from) {
  if (!from->first) return;
  from->first->previous = list->last;
  if (list->last) list->last->next = from->first;
  else list->first = from->first;
  list->last = from->last;
  from->first = from->last = NULL;
}

#define XE_READY_LEVELS 32

typedef struct xe_ready_queue {
  xe_ready_list levels[XE_READY_LEVELS]; /* 31 goes first */
  retro_atomic_int_t summary;            /* a bit for each that has any */
} xe_ready_queue;

static INLINE uint32_t xe_ready_queue_summary(xe_ready_queue *queue) {
  return (uint32_t)retro_atomic_load_relaxed_int(&queue->summary);
}

static INLINE void xe_ready_queue_add(xe_ready_queue *queue,
    xe_ready_link *link, int level, int first) {
  if (first) xe_ready_list_prepend(&queue->levels[level], link);
  else xe_ready_list_append(&queue->levels[level], link);
  retro_atomic_store_relaxed_int(&queue->summary,
      (int)(xe_ready_queue_summary(queue) | ((uint32_t)1 << level)));
}

/* |level| is the one it was added at. */
static INLINE void xe_ready_queue_remove(xe_ready_queue *queue,
    xe_ready_link *link, int level) {
  xe_ready_list_remove(&queue->levels[level], link);
  if (!queue->levels[level].first)
    retro_atomic_store_relaxed_int(&queue->summary,
        (int)(xe_ready_queue_summary(queue) & ~((uint32_t)1 << level)));
}

/* The highest level in a summary, or -1. */
static INLINE int xe_ready_highest(uint32_t summary) {
  int level = 31;
  if (!summary) return -1;
  if (!(summary & 0xFFFF0000u)) { summary <<= 16; level -= 16; }
  if (!(summary & 0xFF000000u)) { summary <<= 8; level -= 8; }
  if (!(summary & 0xF0000000u)) { summary <<= 4; level -= 4; }
  if (!(summary & 0xC0000000u)) { summary <<= 2; level -= 2; }
  if (!(summary & 0x80000000u)) level -= 1;
  return level;
}

/* What goes first if |first| of the level it is at does not. */
static INLINE xe_ready_link *xe_ready_queue_after(xe_ready_queue *queue,
    const xe_ready_link *first, int level) {
  uint32_t others = xe_ready_queue_summary(queue) & ~((uint32_t)1 << level);
  const int other = xe_ready_highest(others);
  if (first->next && other < level) return first->next;
  return other < 0 ? NULL : queue->levels[other].first;
}

#endif
