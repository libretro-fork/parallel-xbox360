/* Pages of guest memory a title writes again and again while draws read them,
 * as vertex buffers filled every frame. To protect such a page against writes
 * costs a change of protection for every draw that first uses it, a fault when
 * the title writes it next, and another change. These are not protected: a
 * hash of what the GPU was given last is kept, and compared when a draw asks
 * for the page.
 *
 * A page gets here by being uploaded XE_COMPARED_HOT times, and goes when it
 * was not written for XE_COMPARED_QUIET frames. One thread. MSVC C89. */
#ifndef XE_CORE_COMPARED_PAGES_H
#define XE_CORE_COMPARED_PAGES_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <retro_inline.h>
#include "core_upload_ranges.h"

#define XE_COMPARED_HOT   4u
#define XE_COMPARED_QUIET 16u

typedef struct xe_compared_page {
  uint64_t hash;
  uint32_t batch;         /* the last one it was compared in */
  uint32_t changed_frame;
} xe_compared_page;

typedef struct xe_compared_pages {
  /* By page: how often it was uploaded lately; XE_COMPARED_HOT: compared. */
  uint8_t *uploads;
  xe_compared_page *pages;
  uint32_t page_count, page_log2;
  uint32_t count;         /* of the compared ones */
} xe_compared_pages;

/* Of a page. 64 bits of it are taken for the page. */
typedef uint64_t (*xe_compared_hash)(const void *data, size_t size);

static INLINE void xe_compared_pages_free(xe_compared_pages *s)
{
  free(s->uploads);
  free(s->pages);
  memset(s, 0, sizeof(*s));
}

/* 0 with no memory for it, and then nothing is ever compared. */
static INLINE int xe_compared_pages_init(xe_compared_pages *s,
    uint32_t page_count, uint32_t page_log2)
{
  memset(s, 0, sizeof(*s));
  if (!page_count) return 0;
  s->uploads = (uint8_t*)calloc(page_count, sizeof(*s->uploads));
  s->pages = (xe_compared_page*)calloc(page_count, sizeof(*s->pages));
  if (!s->uploads || !s->pages) {
    xe_compared_pages_free(s);
    return 0;
  }
  s->page_count = page_count;
  s->page_log2 = page_log2;
  return 1;
}

static INLINE int xe_compared_pages_has(const xe_compared_pages *s,
    uint32_t page)
{
  return s->count && s->uploads[page] == XE_COMPARED_HOT;
}

/* From here on they are protected like any other: the GPU writes them, or
 * somebody has to hear of a write at once. */
static INLINE void xe_compared_pages_drop(xe_compared_pages *s,
    uint32_t first, uint32_t last)
{
  uint32_t page;
  if (!s->page_count) return;
  for (page = first; page <= last; ++page) {
    s->count -= s->uploads[page] == XE_COMPARED_HOT;
    s->uploads[page] = 0;
  }
}

/* What the GPU has is gone, or not known. */
static INLINE void xe_compared_pages_clear(xe_compared_pages *s)
{
  if (s->count) xe_compared_pages_drop(s, 0, s->page_count - 1);
}

/* Of the ranges a draw would have uploaded, as none of the pages in them is
 * protected, writes those to `output` that it has to, and returns how many.
 * `output` has room for half as many as there are pages in them, rounded up.
 * `memory` is page 0 and has to be readable in all of the ranges. The title
 * may have written since the last call only if `batch` is another number. */
static INLINE uint32_t xe_compared_pages_filter(xe_compared_pages *s,
    const xe_upload_range *ranges, uint32_t range_count,
    const uint8_t *memory, uint32_t batch, uint32_t frame,
    xe_compared_hash hash_of, xe_upload_range *output)
{
  const size_t size = (size_t)1 << s->page_log2;
  uint32_t i, count = 0;
  for (i = 0; i < range_count; ++i) {
    uint32_t page = ranges[i].first;
    const uint32_t end = page + ranges[i].second;
    int open = 0;
    for (; page < end; ++page) {
      const uint8_t *now = memory + ((size_t)page << s->page_log2);
      xe_compared_page *kept = &s->pages[page];
      int upload = 1;
      if (s->uploads[page] == XE_COMPARED_HOT) {
        if (kept->batch == batch) {
          upload = 0;
        } else {
          /* Before the upload reads it: written in between, it is another
           * one the next time. */
          const uint64_t hash = hash_of(now, size);
          if (hash != kept->hash) {
            kept->hash = hash;
            kept->batch = batch;
            kept->changed_frame = frame;
          } else if (frame - kept->changed_frame >= XE_COMPARED_QUIET) {
            /* Uploaded once more, and protected with that. */
            xe_compared_pages_drop(s, page, page);
          } else {
            kept->batch = batch;
            upload = 0;
          }
        }
      } else if (++s->uploads[page] == XE_COMPARED_HOT) {
        ++s->count;
        kept->hash = hash_of(now, size);
        kept->batch = batch;
        kept->changed_frame = frame;
      }
      if (!upload) {
        open = 0;
      } else if (open) {
        ++output[count - 1].second;
      } else {
        output[count].first = page;
        output[count++].second = 1;
        open = 1;
      }
    }
  }
  return count;
}

/* Of the pages from *first to last, the next that are not compared: 0 with no
 * more, else how many from *first on. */
static INLINE uint32_t xe_compared_pages_others(const xe_compared_pages *s,
    uint32_t *first, uint32_t last)
{
  uint32_t end;
  while (*first <= last && xe_compared_pages_has(s, *first)) ++*first;
  if (*first > last) return 0;
  if (!s->count) return last - *first + 1;
  for (end = *first + 1; end <= last && !xe_compared_pages_has(s, end); ++end)
    {}
  return end - *first;
}

#endif
