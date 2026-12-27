/* Things by when they are due, the earliest at hand, those due at once in the
 * order they came. A binary heap in one array. No locking. */
#ifndef XE_CORE_TIMER_HEAP_H
#define XE_CORE_TIMER_HEAP_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

typedef struct xe_timer_entry {
  int64_t due;
  uint64_t order;
  void *item;
} xe_timer_entry;

/* Zeroes are an empty one. */
typedef struct xe_timer_heap {
  xe_timer_entry *entries;
  uint32_t count;
  uint32_t capacity;
  uint64_t order;
} xe_timer_heap;

static INLINE bool xe_timer_before(const xe_timer_entry *a,
    const xe_timer_entry *b) {
  return a->due != b->due ? a->due < b->due : a->order < b->order;
}

static INLINE void xe_timer_heap_down_(xe_timer_heap *heap, uint32_t at,
    xe_timer_entry entry) {
  uint32_t child;
  while ((child = at * 2 + 1) < heap->count) {
    if (child + 1 < heap->count &&
        xe_timer_before(&heap->entries[child + 1], &heap->entries[child]))
      ++child;
    if (!xe_timer_before(&heap->entries[child], &entry)) break;
    heap->entries[at] = heap->entries[child];
    at = child;
  }
  heap->entries[at] = entry;
}

/* False without memory for it: it is still the caller's. */
static INLINE bool xe_timer_heap_push(xe_timer_heap *heap, int64_t due,
    void *item) {
  xe_timer_entry entry;
  uint32_t at, parent;
  if (heap->count == heap->capacity) {
    const uint32_t capacity = heap->capacity ? heap->capacity * 2 : 64;
    xe_timer_entry *entries;
    if (heap->capacity >= 0x4000000u) return false;
    entries = (xe_timer_entry *)realloc(heap->entries,
        (size_t)capacity * sizeof(*entries));
    if (!entries) return false;
    heap->entries = entries;
    heap->capacity = capacity;
  }
  entry.due = due;
  entry.order = heap->order++;
  entry.item = item;
  for (at = heap->count++; at; at = parent) {
    parent = (at - 1) / 2;
    if (!xe_timer_before(&entry, &heap->entries[parent])) break;
    heap->entries[at] = heap->entries[parent];
  }
  heap->entries[at] = entry;
  return true;
}

/* The earliest, taken out, or null. */
static INLINE void *xe_timer_heap_pop(xe_timer_heap *heap) {
  void *item;
  if (!heap->count) return NULL;
  item = heap->entries[0].item;
  if (--heap->count)
    xe_timer_heap_down_(heap, 0, heap->entries[heap->count]);
  return item;
}

/* Takes out those that @is_done says are, which it may destroy. */
static INLINE void xe_timer_heap_sweep(xe_timer_heap *heap,
    bool (*is_done)(void *item)) {
  uint32_t i, kept = 0;
  for (i = 0; i < heap->count; ++i)
    if (!is_done(heap->entries[i].item))
      heap->entries[kept++] = heap->entries[i];
  if (kept == heap->count) return;
  heap->count = kept;
  for (i = kept / 2; i--;) xe_timer_heap_down_(heap, i, heap->entries[i]);
}

/* What is in it is the user's to destroy first. */
static INLINE void xe_timer_heap_free(xe_timer_heap *heap) {
  free(heap->entries);
  memset(heap, 0, sizeof(*heap));
}

#endif
