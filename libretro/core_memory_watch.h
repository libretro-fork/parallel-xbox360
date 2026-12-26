/* Who is to be told when guest memory is written: ranges of host pages, each
 * told once and then gone. All of it is under the lock of whoever tells of
 * writes, on any thread. The memory for it is taken once, at the start, and
 * the host has it only as far as it was used.
 *
 * Memory is in stretches of 4 MB, and a range is listed in each it is in,
 * together with its pages: a write looks through the lists of its stretches
 * and at nothing else of a range it does not meet. */
#ifndef XE_CORE_MEMORY_WATCH_H
#define XE_CORE_MEMORY_WATCH_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_WATCHES 65536
#define XE_WATCH_PLACES (XE_WATCHES * 2)
#define XE_WATCH_STRETCH_LOG2 22
#define XE_WATCH_STRETCHES (0x20000000u >> XE_WATCH_STRETCH_LOG2)

/* The user's part of one that is there. */
typedef struct xe_watch {
  void (*callback)(void); /* of the user's own type */
  void *context;
  void *data;
  uint64_t argument;
  uint32_t place; /* its first, + 1; 0 when it is not there */
  uint32_t next;  /* of the free ones, + 1 */
} xe_watch;

/* Where a range is listed; all links are + 1, 0 for none. */
typedef struct xe_watch_place {
  uint32_t first, last; /* pages */
  uint32_t watch;       /* without + 1 */
  uint32_t further;     /* the range's in the next stretch; of the free ones */
  uint32_t before, after;
} xe_watch_place;

/* Zeroes are one without memory, in which nothing can be watched. */
typedef struct xe_memory_watch {
  xe_watch *watches;
  xe_watch_place *places;
  uint32_t page_log2;
  uint32_t watches_used, places_used; /* that were ever given out */
  uint32_t watches_free, places_free; /* given back, + 1 */
  uint32_t lists[XE_WATCH_STRETCHES];
} xe_memory_watch;

/* Where to go on looking for the ranges a write meets. */
typedef struct xe_watch_cursor {
  uint32_t first, last; /* pages */
  uint32_t stretch, stretch_last;
  uint32_t place; /* + 1 */
} xe_watch_cursor;

static INLINE bool xe_memory_watch_init(xe_memory_watch *w,
    uint32_t page_log2) {
  memset(w, 0, sizeof(*w));
  w->page_log2 = page_log2;
  /* Pages of large zeroed blocks are the system's until they are used. */
  w->watches = (xe_watch *)calloc(XE_WATCHES, sizeof(*w->watches));
  w->places = (xe_watch_place *)calloc(XE_WATCH_PLACES, sizeof(*w->places));
  if (w->watches && w->places) return true;
  free(w->watches);
  free(w->places);
  memset(w, 0, sizeof(*w));
  return false;
}

static INLINE void xe_memory_watch_free(xe_memory_watch *w) {
  free(w->watches);
  free(w->places);
  memset(w, 0, sizeof(*w));
}

static INLINE uint32_t xe_watch_take_place(xe_memory_watch *w) {
  uint32_t place = w->places_free;
  if (place) w->places_free = w->places[place - 1].further;
  else if (w->places_used < XE_WATCH_PLACES) place = ++w->places_used;
  return place;
}

/* Ends the watching. It is there. */
static INLINE void xe_memory_watch_remove(xe_memory_watch *w,
    xe_watch *watch) {
  uint32_t number = watch->place;
  uint32_t stretch = w->places[number - 1].first << w->page_log2 >>
      XE_WATCH_STRETCH_LOG2;
  while (number) {
    xe_watch_place *place = &w->places[number - 1];
    const uint32_t further = place->further;
    if (place->before) w->places[place->before - 1].after = place->after;
    else w->lists[stretch] = place->after;
    if (place->after) w->places[place->after - 1].before = place->before;
    place->further = w->places_free;
    w->places_free = number;
    number = further;
    ++stretch;
  }
  watch->place = 0;
  watch->next = w->watches_free;
  w->watches_free = (uint32_t)(watch - w->watches) + 1;
}

/* Watches the pages from @first to @last, that are in memory. It stays where
 * it is until it is removed or taken; the caller fills in its part. Null if
 * there is no room: nobody will tell of writes there. */
static INLINE xe_watch *xe_memory_watch_add(xe_memory_watch *w,
    uint32_t first, uint32_t last) {
  uint32_t stretch = first << w->page_log2 >> XE_WATCH_STRETCH_LOG2;
  const uint32_t stretch_last = last << w->page_log2 >> XE_WATCH_STRETCH_LOG2;
  uint32_t number = w->watches_free, previous = 0;
  xe_watch *watch;
  if (!w->watches) return NULL;
  if (number) w->watches_free = w->watches[number - 1].next;
  else if (w->watches_used < XE_WATCHES) number = ++w->watches_used;
  else return NULL;
  watch = &w->watches[number - 1];
  watch->place = 0;
  for (; stretch <= stretch_last; ++stretch) {
    const uint32_t taken = xe_watch_take_place(w);
    xe_watch_place *place;
    if (!taken) {
      if (previous) {
        xe_memory_watch_remove(w, watch);
      } else {
        watch->next = w->watches_free;
        w->watches_free = number;
      }
      return NULL;
    }
    place = &w->places[taken - 1];
    place->first = first;
    place->last = last;
    place->watch = number - 1;
    place->further = 0;
    place->before = 0;
    place->after = w->lists[stretch];
    if (place->after) w->places[place->after - 1].before = taken;
    w->lists[stretch] = taken;
    if (previous) w->places[previous - 1].further = taken;
    else watch->place = taken;
    previous = taken;
  }
  return watch;
}

/* A write to the pages from @first to @last, that are in memory. */
static INLINE void xe_memory_watch_written(const xe_memory_watch *w,
    uint32_t first, uint32_t last, xe_watch_cursor *cursor) {
  cursor->first = first;
  cursor->last = last;
  cursor->stretch = first << w->page_log2 >> XE_WATCH_STRETCH_LOG2;
  cursor->stretch_last = last << w->page_log2 >> XE_WATCH_STRETCH_LOG2;
  cursor->place = w->lists[cursor->stretch];
}

/* The next it meets, which is no longer there, or false after the last. No
 * other may be added or removed until then. */
static INLINE bool xe_memory_watch_next(xe_memory_watch *w,
    xe_watch_cursor *cursor, xe_watch *hit) {
  for (;;) {
    while (cursor->place) {
      const xe_watch_place *place = &w->places[cursor->place - 1];
      cursor->place = place->after;
      if (place->first <= cursor->last && place->last >= cursor->first) {
        xe_watch *watch = &w->watches[place->watch];
        *hit = *watch;
        xe_memory_watch_remove(w, watch);
        return true;
      }
    }
    if (cursor->stretch >= cursor->stretch_last) return false;
    cursor->place = w->lists[++cursor->stretch];
  }
}

#endif
