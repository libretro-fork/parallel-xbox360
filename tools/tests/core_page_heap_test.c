/* A guest heap's page table and free runs (libretro/core_page_heap.h),
 * against a plain array of what every page ought to be. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_page_heap.h"

#define CHECK(x) do { if (!(x)) { \
  fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

enum { PAGES = 61 };

typedef struct model_page {
  uint32_t base, count, allocated, current, state;
} model_page;

static model_page model[PAGES];
static xe_page_heap heap;
static uint32_t seed = 1;

static uint32_t draw(uint32_t limit) {
  seed = seed * 1103515245u + 12345u;
  return (seed >> 8) % limit;
}

static void check_all(void) {
  uint32_t i, run = 0, free_pages = 0;
  for (i = 0; i < PAGES; ++i) {
    uint64_t page = xe_page_at(&heap, i);
    CHECK(xe_page_state(page) == model[i].state);
    if (!model[i].state) {
      CHECK(!page);
      ++free_pages;
      if (!i || model[i - 1].state) {
        uint32_t end = i;
        while (end < PAGES && !model[end].state) ++end;
        CHECK(run < heap.run_count && heap.runs[run].first == i);
        CHECK(heap.runs[run].count == end - i);
        ++run;
      }
      continue;
    }
    CHECK(xe_page_base(page) == model[i].base);
    CHECK(xe_page_region(page) == model[i].count);
    CHECK(xe_page_allocated_protect(page) == model[i].allocated);
    CHECK(xe_page_protect(page) == model[i].current);
  }
  CHECK(run == heap.run_count && free_pages == heap.free_pages);
}

static int find_plain(uint32_t count, uint32_t stride, uint32_t low,
    uint32_t high, int top_down, uint32_t *first) {
  uint32_t start, i;
  int found = 0;
  if (high > PAGES) high = PAGES;
  if (top_down) high -= high % stride;
  for (start = 0; start + count <= high; start += stride) {
    if (start < low) continue;
    for (i = start; i < start + count && !model[i].state; ++i) {}
    if (i < start + count) continue;
    *first = start;
    found = 1;
    if (!top_down) break;
  }
  return found;
}

static void place(uint32_t first, uint32_t count, uint32_t protect,
    uint32_t state) {
  uint32_t i;
  for (i = first; i < first + count; ++i) {
    if (state & XE_PAGE_RESERVED) {
      model[i].base = first;
      model[i].count = count;
    }
    model[i].allocated = model[i].current = protect;
    model[i].state = state | XE_PAGE_RESERVED;
  }
  xe_page_heap_place(&heap, first, count, protect, state);
}

static void step(void) {
  uint32_t first = draw(PAGES), count = 1 + draw(draw(3) ? 6 : PAGES), i;
  uint32_t last, protect = draw(16), state = 1 + draw(3), asked, now, other;
  if (count > PAGES - first) count = PAGES - first;
  last = first + count - 1;
  switch (draw(8)) {
  case 0: case 1: {
    uint32_t stride = 1 + draw(5), low = draw(PAGES), high = draw(PAGES + 8);
    int down = (int)draw(2), found = find_plain(count, stride, low, high, down,
                                 &other);
    CHECK(xe_page_heap_find(&heap, count, stride, low, high, down, &now) ==
          found);
    if (!found) break;
    CHECK(now == other);
    place(now, count, protect, state | XE_PAGE_RESERVED);
    break;
  }
  case 2: {
    int fits = 1, all = 1;
    for (i = first; i <= last; ++i) {
      if (model[i].state) fits = 0;
      else all = 0;
    }
    asked = state;
    now = (uint32_t)xe_page_heap_can_place(&heap, first, count, &asked);
    CHECK(now == (uint32_t)(state != XE_PAGE_RESERVED || fits));
    CHECK(asked == (state == XE_PAGE_COMMITTED && !all ? 3 : state));
    if (now) place(first, count, protect, asked);
    break;
  }
  case 3: case 4:
    /* Most pages start no region. */
    if (draw(4)) first = model[first].base;
    count = model[first].state && model[first].base == first
                ? model[first].count : 0;
    CHECK(xe_page_heap_release(&heap, first) == count);
    memset(model + first, 0, count * sizeof(*model));
    break;
  case 5:
    xe_page_heap_decommit(&heap, first, last);
    for (i = first; i <= last; ++i) model[i].state &= XE_PAGE_RESERVED;
    break;
  case 6: {
    int one = 1, same = 1;
    for (i = first; i <= last; ++i) {
      if (!(model[i].state & 2) || model[i].base != model[first].base) one = 0;
      if (model[i].current != protect) same = 0;
    }
    CHECK(xe_page_heap_is_committed(&heap, first, last) == one);
    CHECK(xe_page_heap_is_protected(&heap, first, last, protect) ==
        (one && same));
    if (!one) break;
    xe_page_heap_protect(&heap, first, last, protect);
    for (i = first; i <= last; ++i) model[i].current = protect;
    CHECK(xe_page_heap_is_protected(&heap, first, last, protect));
    break;
  }
  default: {
    int most = 0, least = XE_ACCESS_WRITE, none = 1;
    uint32_t limit = 1 + draw(PAGES), end = PAGES;
    for (i = first; i <= last; ++i) {
      int access = xe_protect_access(model[i].current);
      if (model[i].state & 2 && access > most) most = access;
      if (access < least) least = access;
      if (model[i].state) none = 0;
    }
    CHECK(xe_page_heap_most_access(&heap, first, last) == most);
    CHECK(xe_page_heap_least_access(&heap, first, last) == least);
    CHECK(xe_page_heap_is_free(&heap, first, last) == none);
    if (model[first].state) end = model[first].base + model[first].count;
    if (end > PAGES) end = PAGES;
    for (i = first + 1; i < end && i - first < limit; ++i)
      if (model[i].state != model[first].state ||
          (model[i].state && (model[i].base != model[first].base ||
                              model[i].current != model[first].current)))
        break;
    CHECK(xe_page_heap_alike(&heap, first, limit) == i - first);
  }
  }
}

static void test_edges(void) {
  xe_page_heap edge;
  uint32_t first, size, i;
  CHECK(!xe_page_heap_init(&edge, 0));
  CHECK(!xe_page_heap_init(&edge, XE_PAGE_MAX + 1));
  CHECK(xe_page_heap_init(&edge, 8));
  /* Nothing starts at a free page, the first one either: its region of 0
   * pages used to be walked as 4 billion. Nor past the table. */
  CHECK(!xe_page_heap_release(&edge, 0) && !xe_page_heap_release(&edge, 7));
  CHECK(!xe_page_heap_release(&edge, 8) &&
        !xe_page_heap_release(&edge, 0xFFFFFFFFu));
  CHECK(!xe_page_heap_find(&edge, 0, 1, 0, 8, 0, &first));
  CHECK(!xe_page_heap_find(&edge, 1, 0, 0, 8, 0, &first));
  CHECK(!xe_page_heap_find(&edge, 9, 1, 0, 100, 1, &first));
  CHECK(xe_page_heap_find(&edge, 8, 1, 0, 100, 1, &first) && !first);
  CHECK(!xe_page_heap_find(&edge, 1, 0x80000000u, 1, 8, 0, &first));
  /* As many runs as there can be. */
  for (i = 0; i < 8; i += 2) xe_page_heap_place(&edge, i, 1, 3, 3);
  CHECK(edge.run_count == 4 && edge.free_pages == 4);
  /* A region made over a part of another, freed, and the other after it: the
   * pages between are free once, not twice. */
  xe_page_heap_place(&edge, 0, 8, 3, 3);
  CHECK(!edge.run_count && !edge.free_pages);
  xe_page_heap_place(&edge, 2, 3, 3, 3);
  CHECK(xe_page_heap_release(&edge, 2) == 3 && edge.free_pages == 3);
  CHECK(xe_page_heap_release(&edge, 0) == 8 && edge.free_pages == 8);
  CHECK(edge.run_count == 1 && edge.runs[0].count == 8);
  xe_page_heap_free(&edge);

  CHECK(xe_page_round(0, 4096, 65536, &size) && size == 4096);
  CHECK(xe_page_round(4097, 4096, 65536, &size) && size == 8192);
  CHECK(xe_page_round(65536, 4096, 65536, &size) && size == 65536);
  CHECK(!xe_page_round(65537, 4096, 65536, &size));
  CHECK(!xe_page_round(0xFFFFF001u, 4096, 0x40000000u, &size));
}

int main(void) {
  uint32_t round, i;
  test_edges();
  for (round = 0; round < 300; ++round) {
    memset(model, 0, sizeof(model));
    CHECK(xe_page_heap_init(&heap, PAGES));
    check_all();
    for (i = 0; i < 400; ++i) {
      step();
      check_all();
    }
    /* The runs found again are the runs kept. */
    heap.run_count = heap.free_pages = 0;
    xe_page_heap_rebuild(&heap);
    check_all();
    xe_page_heap_free(&heap);
  }
  puts("PASS: guest heap pages and free runs, 120,000 steps against a plain "
       "table");
  return 0;
}
