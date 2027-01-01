#include "libretro/core_page_heap.h"

#include <stdlib.h>
#include <string.h>

int xe_page_heap_init(xe_page_heap *heap, uint32_t page_count) {
  memset(heap, 0, sizeof(*heap));
  if (!page_count || page_count > XE_PAGE_MAX) return 0;
  heap->pages = (retro_atomic_64_t *)calloc(page_count, sizeof(*heap->pages));
  /* Every other page free is the most runs there can be. */
  heap->runs = (xe_page_free_run *)calloc(page_count / 2 + 1,
                                          sizeof(*heap->runs));
  if (!heap->pages || !heap->runs) {
    xe_page_heap_free(heap);
    return 0;
  }
  /* Left untouched, most of the two is never backed by memory. */
  heap->page_count = heap->free_pages = page_count;
  heap->run_count = 1;
  heap->runs[0].count = page_count;
  return 1;
}

void xe_page_heap_free(xe_page_heap *heap) {
  free(heap->pages);
  free(heap->runs);
  memset(heap, 0, sizeof(*heap));
}

void xe_page_heap_rebuild(xe_page_heap *heap) {
  uint32_t page = 0, first;
  heap->run_count = heap->free_pages = 0;
  while (page < heap->page_count) {
    if (xe_page_state(xe_page_at(heap, page))) {
      ++page;
      continue;
    }
    for (first = page; page < heap->page_count &&
                       !xe_page_state(xe_page_at(heap, page));)
      ++page;
    heap->runs[heap->run_count].first = first;
    heap->runs[heap->run_count].count = page - first;
    ++heap->run_count;
    heap->free_pages += page - first;
  }
}

/* The first run that begins after @page. */
static uint32_t run_after(const xe_page_heap *heap, uint32_t page) {
  uint32_t low = 0, high = heap->run_count;
  while (low < high) {
    uint32_t middle = low + (high - low) / 2;
    if (heap->runs[middle].first > page) high = middle;
    else low = middle + 1;
  }
  return low;
}

/* Puts @with in the place of @drop runs from @index on. */
static void replace_runs(xe_page_heap *heap, uint32_t index, uint32_t drop,
    const xe_page_free_run *with, uint32_t count) {
  if (drop != count) {
    memmove(heap->runs + index + count, heap->runs + index + drop,
        (heap->run_count - index - drop) * sizeof(*heap->runs));
    heap->run_count = heap->run_count - drop + count;
  }
  if (count) memcpy(heap->runs + index, with, count * sizeof(*with));
}

/* Pages @first to @end - 1 are free no longer, those of them that were. */
static void take_pages(xe_page_heap *heap, uint32_t first, uint32_t end) {
  xe_page_free_run left[2];
  uint32_t index = run_after(heap, first), drop, count = 0;
  if (index && heap->runs[index - 1].first + heap->runs[index - 1].count >
                   first)
    --index;
  for (drop = 0; index + drop < heap->run_count &&
                 heap->runs[index + drop].first < end; ++drop) {
    const xe_page_free_run *run = heap->runs + index + drop;
    uint32_t run_end = run->first + run->count;
    uint32_t from = run->first > first ? run->first : first;
    uint32_t to = run_end < end ? run_end : end;
    heap->free_pages -= to - from;
    if (run->first < first) {
      left[count].first = run->first;
      left[count++].count = first - run->first;
    }
    if (run_end > end) {
      left[count].first = end;
      left[count++].count = run_end - end;
    }
  }
  if (drop) replace_runs(heap, index, drop, left, count);
}

/* Pages @first to @end - 1 are free, whatever they were. */
static void give_pages(xe_page_heap *heap, uint32_t first, uint32_t end) {
  xe_page_free_run whole;
  uint32_t index = run_after(heap, first), drop = 0;
  uint32_t free_pages = heap->free_pages;
  if (index && heap->runs[index - 1].first + heap->runs[index - 1].count >=
                   first)
    --index;
  for (; index + drop < heap->run_count &&
         heap->runs[index + drop].first <= end; ++drop) {
    const xe_page_free_run *run = heap->runs + index + drop;
    if (run->first < first) first = run->first;
    if (run->first + run->count > end) end = run->first + run->count;
    free_pages -= run->count;
  }
  whole.first = first;
  whole.count = end - first;
  heap->free_pages = free_pages + whole.count;
  replace_runs(heap, index, drop, &whole, 1);
}

int xe_page_heap_find(const xe_page_heap *heap, uint32_t count,
    uint32_t stride, uint32_t low, uint32_t high, int top_down,
    uint32_t *first) {
  uint32_t index;
  if (!count || !stride) return 0;
  if (high > heap->page_count) high = heap->page_count;
  if (low >= high || count > high - low) return 0;
  if (top_down) {
    /* The search has always left the pages past the last whole stride. */
    high -= high % stride;
    for (index = run_after(heap, high); index--;) {
      const xe_page_free_run *run = heap->runs + index;
      uint32_t end = run->first + run->count, start;
      if (end <= low) break;
      if (run->count < count) continue;
      if (end > high) end = high;
      if (end < count) continue;
      start = end - count;
      start -= start % stride;
      if (start >= run->first && start >= low) {
        *first = start;
        return 1;
      }
    }
    return 0;
  }
  index = run_after(heap, low);
  if (index) --index;
  for (; index < heap->run_count; ++index) {
    const xe_page_free_run *run = heap->runs + index;
    uint32_t end = run->first + run->count;
    uint32_t start = run->first > low ? run->first : low;
    if (run->first >= high) break;
    if (end > high) end = high;
    if (end < count) continue;
    if (start % stride) {
      if (stride - start % stride > end) continue;
      start += stride - start % stride;
    }
    if (start <= end - count) {
      *first = start;
      return 1;
    }
  }
  return 0;
}

int xe_page_heap_can_place(const xe_page_heap *heap, uint32_t first,
    uint32_t count, uint32_t *state) {
  uint32_t i;
  if (*state != XE_PAGE_RESERVED && *state != XE_PAGE_COMMITTED) return 1;
  for (i = first; i < first + count; ++i) {
    uint32_t now = xe_page_state(xe_page_at(heap, i));
    if (*state == XE_PAGE_RESERVED) {
      if (now) return 0;
    } else if (!(now & XE_PAGE_RESERVED)) {
      *state |= XE_PAGE_RESERVED;
      break;
    }
  }
  return 1;
}

void xe_page_heap_place(xe_page_heap *heap, uint32_t first, uint32_t count,
    uint32_t protect, uint32_t state) {
  uint32_t i;
  uint64_t page = xe_page_make(first, count, protect, protect,
      state | XE_PAGE_RESERVED);
  if (state & XE_PAGE_RESERVED) {
    for (i = first; i < first + count; ++i) xe_page_put(heap, i, page);
    take_pages(heap, first, first + count);
    return;
  }
  for (i = first; i < first + count; ++i) {
    uint64_t now = xe_page_at(heap, i);
    xe_page_put(heap, i, xe_page_make(xe_page_base(now), xe_page_region(now),
        protect, protect, state | XE_PAGE_RESERVED));
  }
}

uint32_t xe_page_heap_release(xe_page_heap *heap, uint32_t first) {
  uint64_t page;
  uint32_t count, i;
  if (first >= heap->page_count) return 0;
  page = xe_page_at(heap, first);
  count = xe_page_region(page);
  if (!xe_page_state(page) || xe_page_base(page) != first || !count ||
      count > heap->page_count - first)
    return 0;
  for (i = first; i < first + count; ++i) xe_page_put(heap, i, 0);
  give_pages(heap, first, first + count);
  return count;
}

void xe_page_heap_decommit(xe_page_heap *heap, uint32_t first,
    uint32_t last) {
  for (; first <= last; ++first)
    xe_page_put(heap, first, xe_page_at(heap, first) &
        ~((uint64_t)XE_PAGE_COMMITTED << XE_PAGE_STATE_SHIFT));
}

int xe_page_heap_is_committed(const xe_page_heap *heap, uint32_t first,
    uint32_t last) {
  uint32_t base = xe_page_base(xe_page_at(heap, first));
  for (; first <= last; ++first) {
    if (xe_page_base(xe_page_at(heap, first)) != base ||
        !(xe_page_state(xe_page_at(heap, first)) & XE_PAGE_COMMITTED))
      return 0;
  }
  return 1;
}

int xe_page_heap_is_protected(const xe_page_heap *heap, uint32_t first,
    uint32_t last, uint32_t protect) {
  const uint32_t base = xe_page_base(xe_page_at(heap, first));
  for (; first <= last; ++first) {
    const uint64_t page = xe_page_at(heap, first);
    if (xe_page_base(page) != base || xe_page_protect(page) != (protect & 15) ||
        !(xe_page_state(page) & XE_PAGE_COMMITTED))
      return 0;
  }
  return 1;
}

void xe_page_heap_protect(xe_page_heap *heap, uint32_t first, uint32_t last,
    uint32_t protect) {
  for (; first <= last; ++first)
    xe_page_put(heap, first,
        (xe_page_at(heap, first) & ~((uint64_t)15 << XE_PAGE_CURRENT_SHIFT)) |
        (uint64_t)(protect & 15) << XE_PAGE_CURRENT_SHIFT);
}

uint32_t xe_page_heap_alike(const xe_page_heap *heap, uint32_t first,
    uint32_t limit) {
  uint64_t page = xe_page_at(heap, first);
  uint32_t end = heap->page_count, i = first + 1;
  /* The protection a page was made with does not tell it apart. */
  uint64_t mask = (uint64_t)XE_PAGE_MAX | (uint64_t)15 << XE_PAGE_CURRENT_SHIFT |
                  (uint64_t)3 << XE_PAGE_STATE_SHIFT;
  if (!xe_page_state(page)) {
    /* Free pages: the run knows. */
    uint32_t index = run_after(heap, first);
    if (index) {
      const xe_page_free_run *run = heap->runs + index - 1;
      if (run->first + run->count > first) i = run->first + run->count;
    }
    return i - first < limit ? i - first : limit;
  }
  if (xe_page_base(page) + xe_page_region(page) < end)
    end = xe_page_base(page) + xe_page_region(page);
  while (i < end && i - first < limit &&
         !((xe_page_at(heap, i) ^ page) & mask))
    ++i;
  return i - first;
}

int xe_page_heap_is_free(const xe_page_heap *heap, uint32_t first,
    uint32_t last) {
  uint32_t index = run_after(heap, first);
  if (!index) return 0;
  --index;
  return heap->runs[index].first + heap->runs[index].count > last;
}

int xe_page_heap_least_access(const xe_page_heap *heap, uint32_t first,
    uint32_t last) {
  int readable = 1, writable = 1;
  for (; first <= last; ++first) {
    uint32_t protect = xe_page_protect(xe_page_at(heap, first));
    if (!(protect & XE_PAGE_READ)) return XE_ACCESS_NONE;
    if (!(protect & (XE_PAGE_WRITE | XE_PAGE_WRITE_COMBINE))) writable = 0;
  }
  return writable && readable ? XE_ACCESS_WRITE : XE_ACCESS_READ;
}
