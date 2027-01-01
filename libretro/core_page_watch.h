/* Which host pages of a heap of guest memory are watched, for writes and for
 * any access, and what of guest memory they hold. Bits for 64 pages at a time,
 * under the lock of whoever protects the pages. */
#ifndef XE_CORE_PAGE_WATCH_H
#define XE_CORE_PAGE_WATCH_H

#include <stdint.h>

#include <compat/intrinsics.h>
#include <retro_inline.h>

#define XE_WATCH_WRITES 1 /* told of writes */
#define XE_WATCH_READS 2  /* told of the first access of any kind */
#define XE_WATCH_BOTH (XE_WATCH_WRITES | XE_WATCH_READS)
#define XE_WATCH_NO_PAGE UINT32_MAX

typedef struct xe_page_watch {
  uint64_t writes, reads;
} xe_page_watch;

/* Those of pages @first to @last that are in the word. */
static INLINE uint64_t xe_page_watch_mask(uint32_t word, uint32_t first,
    uint32_t last) {
  uint64_t mask = ~(uint64_t)0;
  if (word == first >> 6) mask &= ~(uint64_t)0 << (first & 63);
  if (word == last >> 6) mask &= ~(uint64_t)0 >> (63 - (last & 63));
  return mask;
}

static INLINE uint64_t xe_page_watch_bits(const xe_page_watch *word,
    int kinds) {
  return (kinds & XE_WATCH_WRITES ? word->writes : 0) |
      (kinds & XE_WATCH_READS ? word->reads : 0);
}

/* The first page from @from to @last with any of these watches, or none. */
static INLINE uint32_t xe_page_watch_next(const xe_page_watch *watches,
    uint32_t from, uint32_t last, int kinds) {
  uint32_t word;
  if (from > last) return XE_WATCH_NO_PAGE;
  for (word = from >> 6; word <= last >> 6; ++word) {
    const uint64_t bits = xe_page_watch_bits(&watches[word], kinds) &
        xe_page_watch_mask(word, from, last);
    if (bits) return (word << 6) + compat_ctz_u64(bits);
  }
  return XE_WATCH_NO_PAGE;
}

/* The first one that lacks any of these watches, or none. */
static INLINE uint32_t xe_page_watch_next_without(
    const xe_page_watch *watches, uint32_t from, uint32_t last, int kinds) {
  uint32_t word;
  if (from > last) return XE_WATCH_NO_PAGE;
  for (word = from >> 6; word <= last >> 6; ++word) {
    const uint64_t bits =
        ((kinds & XE_WATCH_WRITES ? ~watches[word].writes : 0) |
         (kinds & XE_WATCH_READS ? ~watches[word].reads : 0)) &
        xe_page_watch_mask(word, from, last);
    if (bits) return (word << 6) + compat_ctz_u64(bits);
  }
  return XE_WATCH_NO_PAGE;
}

/* The last one with any of them. There is one. */
static INLINE uint32_t xe_page_watch_last(const xe_page_watch *watches,
    uint32_t first, uint32_t last, int kinds) {
  uint32_t word = last >> 6;
  for (;;) {
    uint64_t bits = xe_page_watch_bits(&watches[word], kinds) &
        xe_page_watch_mask(word, first, last);
    if (bits) {
      uint32_t bit = 0, step;
      for (step = 32; step; step >>= 1)
        if (bits >> step) {
          bits >>= step;
          bit += step;
        }
      return (word << 6) + bit;
    }
    --word;
  }
}

static INLINE int xe_page_watch_has(const xe_page_watch *watches,
    uint32_t page, int kinds) {
  return (int)(xe_page_watch_bits(&watches[page >> 6], kinds) >> (page & 63) &
      1);
}

static INLINE void xe_page_watch_set(xe_page_watch *watches, uint32_t page,
    int kinds) {
  const uint64_t bit = (uint64_t)1 << (page & 63);
  if (kinds & XE_WATCH_WRITES) watches[page >> 6].writes |= bit;
  if (kinds & XE_WATCH_READS) watches[page >> 6].reads |= bit;
}

static INLINE void xe_page_watch_clear(xe_page_watch *watches, uint32_t first,
    uint32_t last, int kinds) {
  uint32_t word;
  for (word = first >> 6; word <= last >> 6; ++word) {
    const uint64_t keep = ~xe_page_watch_mask(word, first, last);
    if (kinds & XE_WATCH_WRITES) watches[word].writes &= keep;
    if (kinds & XE_WATCH_READS) watches[word].reads &= keep;
  }
}

/* A heap: @offset is how far into its first host page it starts, and @base the
 * physical address of that. */
typedef struct xe_page_watch_heap {
  uint32_t page_log2, offset, base, size;
} xe_page_watch_heap;

typedef struct xe_page_range {
  uint32_t first, last;
} xe_page_range;

typedef struct xe_byte_range {
  uint32_t start, length;
} xe_byte_range;

static INLINE uint32_t xe_page_watch_above(uint32_t a, uint32_t b) {
  return a > b ? a - b : 0;
}

/* @address is into the heap and @length in it, and not 0. */
static INLINE xe_page_range xe_page_watch_pages(const xe_page_watch_heap *heap,
    uint32_t address, uint32_t length) {
  xe_page_range pages;
  pages.first = (address + heap->offset) >> heap->page_log2;
  pages.last = (address + length - 1 + heap->offset) >> heap->page_log2;
  return pages;
}

/* The physical memory that is in the pages. */
static INLINE xe_byte_range xe_page_watch_bytes(const xe_page_watch_heap *heap,
    uint32_t first, uint32_t last) {
  const uint32_t start =
      xe_page_watch_above(first << heap->page_log2, heap->offset);
  uint32_t end = xe_page_watch_above((last + 1) << heap->page_log2,
      heap->offset);
  xe_byte_range bytes;
  if (end > heap->size) end = heap->size;
  bytes.start = start + heap->base;
  bytes.length = end - start;
  return bytes;
}

/* No more than this is let go at once around what was written. */
#define XE_WATCH_EXCESS 0x400000u

/* The pages to let go for a write to @written, when all who were told have no
 * use for any more of it from @start to @last, which can be anywhere. */
static INLINE xe_page_range xe_page_watch_widen(
    const xe_page_watch_heap *heap, xe_byte_range written, uint32_t start,
    uint32_t last) {
  const uint32_t written_last = written.start + written.length - 1;
  xe_page_range pages;
  if (start > written.start) start = written.start;
  if (last < written_last) last = written_last;
  if (start < (written.start & ~(XE_WATCH_EXCESS - 1)))
    start = written.start & ~(XE_WATCH_EXCESS - 1);
  if (last > (written_last | (XE_WATCH_EXCESS - 1)))
    last = written_last | (XE_WATCH_EXCESS - 1);
  start = xe_page_watch_above(start, heap->base);
  last = xe_page_watch_above(last, heap->base);
  if (start > heap->size - 1) start = heap->size - 1;
  if (last > heap->size - 1) last = heap->size - 1;
  pages.first = (start + heap->offset) >> heap->page_log2;
  pages.last = (last + heap->offset) >> heap->page_log2;
  return pages;
}

/* The pages that are in the @length bytes at @address as a whole. Their old
 * contents are of no use once those are given up. @first after @last if none
 * is. */
static INLINE xe_page_range xe_page_watch_whole(const xe_page_watch_heap *heap,
    uint32_t address, uint32_t length) {
  const uint64_t start = (uint64_t)address + heap->offset;
  const uint32_t first = (uint32_t)((start +
      ((uint32_t)1 << heap->page_log2) - 1) >> heap->page_log2);
  const uint32_t end = (uint32_t)((start + length) >> heap->page_log2);
  xe_page_range pages;
  pages.first = end > first ? first : XE_WATCH_NO_PAGE;
  pages.last = end > first ? end - 1 : 0;
  return pages;
}

#endif
