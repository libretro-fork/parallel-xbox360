/* libretro/core_page_watch.h against a flag for each page, and the ranges of
 * memory against each byte's page. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_page_watch.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define PAGES 320

static uint32_t seed = 12345;
static uint32_t random_below(uint32_t limit) {
  seed ^= seed << 13;
  seed ^= seed >> 17;
  seed ^= seed << 5;
  return seed % limit;
}

static void test_bits(void) {
  xe_page_watch watches[PAGES / 64];
  unsigned char flags[PAGES];
  uint32_t step;
  memset(watches, 0, sizeof(watches));
  memset(flags, 0, sizeof(flags));
  for (step = 0; step < 200000; ++step) {
    const int kinds = 1 + (int)random_below(3);
    uint32_t first = random_below(PAGES), last = random_below(PAGES);
    uint32_t page, next = XE_WATCH_NO_PAGE, without = XE_WATCH_NO_PAGE;
    uint32_t highest = XE_WATCH_NO_PAGE;
    if (random_below(3) == 0) last = first + random_below(4);
    if (last >= PAGES) last = PAGES - 1;
    if (first > last) {
      CHECK(xe_page_watch_next(watches, first, last, kinds) ==
          XE_WATCH_NO_PAGE);
      CHECK(xe_page_watch_next_without(watches, first, last, kinds) ==
          XE_WATCH_NO_PAGE);
      continue;
    }
    for (page = first; page <= last; ++page) {
      if (flags[page] & kinds) {
        highest = page;
        if (next == XE_WATCH_NO_PAGE) next = page;
      }
      if ((flags[page] & kinds) != kinds && without == XE_WATCH_NO_PAGE)
        without = page;
    }
    CHECK(xe_page_watch_next(watches, first, last, kinds) == next);
    CHECK(xe_page_watch_next_without(watches, first, last, kinds) == without);
    if (next != XE_WATCH_NO_PAGE)
      CHECK(xe_page_watch_last(watches, next, last, kinds) == highest);
    CHECK(xe_page_watch_has(watches, first, kinds) ==
        ((flags[first] & kinds) != 0));
    if (random_below(4) == 0) {
      xe_page_watch_clear(watches, first, last, kinds);
      for (page = first; page <= last; ++page) flags[page] &= ~kinds;
    } else if (random_below(8) == 0) {
      for (page = first; page <= last; ++page) {
        xe_page_watch_set(watches, page, kinds);
        flags[page] |= kinds;
      }
    } else {
      xe_page_watch_set(watches, first, kinds);
      flags[first] |= kinds;
    }
  }
}

/* A small heap of each kind: pages of 4 and of 16 KiB, one that starts at 0
 * and one 4 KiB into its first page, whose memory is from 4 KiB on. */
static void test_ranges(void) {
  static const uint32_t shifts[] = {12, 14};
  uint32_t i, step;
  for (i = 0; i < 4; ++i) {
    xe_page_watch_heap heap;
    heap.page_log2 = shifts[i & 1];
    heap.offset = heap.base = i & 2 ? 0x1000 : 0;
    heap.size = 0x1000000 - heap.base;
    for (step = 0; step < 20000; ++step) {
      const uint32_t address = random_below(heap.size);
      uint32_t length = 1 + random_below(0x9000), byte;
      xe_page_range pages, whole, wide;
      xe_byte_range bytes;
      uint32_t start, last, low, high, limit;
      if (length > heap.size - address) length = heap.size - address;
      pages = xe_page_watch_pages(&heap, address, length);
      CHECK(pages.first == (address + heap.offset) >> heap.page_log2);
      CHECK(pages.last ==
          (address + length - 1 + heap.offset) >> heap.page_log2);
      bytes = xe_page_watch_bytes(&heap, pages.first, pages.last);
      /* All of the heap that is in these pages, and nothing else. */
      CHECK(bytes.start >= heap.base &&
          bytes.start - heap.base <= address &&
          bytes.start - heap.base + bytes.length >= address + length &&
          bytes.start - heap.base + bytes.length <= heap.size);
      byte = bytes.start - heap.base;
      CHECK(!byte || ((byte + heap.offset) & ((1u << heap.page_log2) - 1)) == 0);
      byte += bytes.length;
      CHECK(byte == heap.size ||
          ((byte + heap.offset) & ((1u << heap.page_log2) - 1)) == 0);
      /* The pages that are in the range as a whole. */
      whole = xe_page_watch_whole(&heap, address, length);
      low = XE_WATCH_NO_PAGE;
      high = 0;
      for (byte = pages.first; byte <= pages.last; ++byte)
        if (byte << heap.page_log2 >= address + heap.offset &&
            (byte + 1) << heap.page_log2 <= address + length + heap.offset) {
          if (low == XE_WATCH_NO_PAGE) low = byte;
          high = byte;
        }
      CHECK(whole.first == low && whole.last == high);
      /* What is let go has what was written, no more than what all have no use
       * for, and not too much. */
      start = random_below(3) ? random_below(0x2000000) : 0;
      last = random_below(3) ? random_below(0x2000000) : UINT32_MAX;
      wide = xe_page_watch_widen(&heap, bytes, start, last);
      CHECK(wide.first <= pages.first && wide.last >= pages.last);
      limit = bytes.start & ~(XE_WATCH_EXCESS - 1);
      if (start > bytes.start) start = bytes.start;
      if (start < limit) start = limit;
      if (start < heap.base) start = heap.base;
      CHECK(wide.first ==
          (start - heap.base + heap.offset) >> heap.page_log2);
      limit = bytes.start + bytes.length - 1;
      if (last < limit) last = limit;
      if (last > (limit | (XE_WATCH_EXCESS - 1)))
        last = limit | (XE_WATCH_EXCESS - 1);
      last -= heap.base;
      if (last > heap.size - 1) last = heap.size - 1;
      CHECK(wide.last == (last + heap.offset) >> heap.page_log2);
    }
  }
}

int main(void) {
  test_bits();
  test_ranges();
  printf("Page watches: bits, runs, and the memory of pages agree\n");
  return 0;
}
