/* Ranges of pages by their first one, for which all of one goes when any page
 * of it is written. The caller serializes. */
#ifndef XE_CORE_PAGE_EXTENTS_H
#define XE_CORE_PAGE_EXTENTS_H

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_PAGE_EXTENTS 4096

typedef struct xe_page_extent {
  uint32_t first, last;
} xe_page_extent;

/* Zeroes are an empty one. */
typedef struct xe_page_extents {
  uint32_t count;
  xe_page_extent extents[XE_PAGE_EXTENTS];
} xe_page_extents;

/* Of two with one first page the larger is kept. All others are forgotten if
 * there is no room. */
static INLINE void xe_page_extents_add(xe_page_extents *e, uint32_t first,
    uint32_t last) {
  uint32_t i;
  for (i = 0; i < e->count; ++i)
    if (e->extents[i].first == first) {
      if (e->extents[i].last < last) e->extents[i].last = last;
      return;
    }
  if (e->count == XE_PAGE_EXTENTS) e->count = 0;
  e->extents[e->count].first = first;
  e->extents[e->count++].last = last;
}

/* Takes out one that has any of these pages, or returns false. */
static INLINE bool xe_page_extents_take(xe_page_extents *e, uint32_t first,
    uint32_t last, uint32_t *cursor, xe_page_extent *taken) {
  for (; *cursor < e->count; ++*cursor) {
    const xe_page_extent *extent = &e->extents[*cursor];
    if (extent->first > last || extent->last < first) continue;
    *taken = *extent;
    /* The last one takes its place, and is looked at next. */
    e->extents[*cursor] = e->extents[--e->count];
    return true;
  }
  return false;
}

#endif
