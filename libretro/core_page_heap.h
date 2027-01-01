#ifndef XENIA_LIBRETRO_CORE_PAGE_HEAP_H_
#define XENIA_LIBRETRO_CORE_PAGE_HEAP_H_

#include <stddef.h>
#include <stdint.h>

#include <retro_atomic.h>
#include <retro_common_api.h>
#include <retro_inline.h>

/* The page table of a guest memory heap, and the runs of free pages in it.
 * Pages are numbered from the start of the heap; what the table says is
 * applied to host memory elsewhere. Both arrays are as large as they can get
 * from the start. What changes the heap is for one thread at a time. What looks
 * at pages alone is for any, and sees each as it was before or after that. */

/* A page is one 64-bit word, 0 when it is free. */
enum {
  XE_PAGE_BASE_BITS = 20,     /* the first page of its region */
  XE_PAGE_COUNT_SHIFT = 20,   /* the pages the region was made with */
  XE_PAGE_ALLOCATED_SHIFT = 40, /* protection the region was made with */
  XE_PAGE_CURRENT_SHIFT = 44, /* protection now */
  XE_PAGE_STATE_SHIFT = 48,   /* reserved, committed */
  XE_PAGE_BITS = 50,          /* those above are 0 */
  XE_PAGE_MAX = 0xFFFFF
};

enum { XE_PAGE_RESERVED = 1, XE_PAGE_COMMITTED = 2 };

/* Protection bits, and what the host is told of them. */
enum { XE_PAGE_READ = 1, XE_PAGE_WRITE = 2, XE_PAGE_WRITE_COMBINE = 8 };
enum { XE_ACCESS_NONE = 0, XE_ACCESS_READ = 1, XE_ACCESS_WRITE = 3 };

typedef struct xe_page_free_run {
  uint32_t first;
  uint32_t count;
} xe_page_free_run;

typedef struct xe_page_heap {
  retro_atomic_64_t *pages;
  xe_page_free_run *runs; /* by page, and never two that touch */
  uint32_t page_count;
  uint32_t run_count;
  uint32_t free_pages;
} xe_page_heap;

static INLINE uint64_t xe_page_at(const xe_page_heap *heap, uint32_t page) {
  return (uint64_t)retro_atomic_load_relaxed_64(&heap->pages[page]);
}

static INLINE void xe_page_put(xe_page_heap *heap, uint32_t page,
    uint64_t value) {
  retro_atomic_store_relaxed_64(&heap->pages[page], (int64_t)value);
}

static INLINE uint32_t xe_page_base(uint64_t page) {
  return (uint32_t)page & XE_PAGE_MAX;
}

static INLINE uint32_t xe_page_region(uint64_t page) {
  return (uint32_t)(page >> XE_PAGE_COUNT_SHIFT) & XE_PAGE_MAX;
}

static INLINE uint32_t xe_page_allocated_protect(uint64_t page) {
  return (uint32_t)(page >> XE_PAGE_ALLOCATED_SHIFT) & 15;
}

static INLINE uint32_t xe_page_protect(uint64_t page) {
  return (uint32_t)(page >> XE_PAGE_CURRENT_SHIFT) & 15;
}

static INLINE uint32_t xe_page_state(uint64_t page) {
  return (uint32_t)(page >> XE_PAGE_STATE_SHIFT) & 3;
}

static INLINE uint64_t xe_page_make(uint32_t base, uint32_t count,
    uint32_t allocated, uint32_t current, uint32_t state) {
  return (uint64_t)base | (uint64_t)count << XE_PAGE_COUNT_SHIFT |
         (uint64_t)(allocated & 15) << XE_PAGE_ALLOCATED_SHIFT |
         (uint64_t)(current & 15) << XE_PAGE_CURRENT_SHIFT |
         (uint64_t)(state & 3) << XE_PAGE_STATE_SHIFT;
}

static INLINE int xe_protect_access(uint32_t protect) {
  if (!(protect & XE_PAGE_READ)) return XE_ACCESS_NONE;
  return protect & (XE_PAGE_WRITE | XE_PAGE_WRITE_COMBINE) ? XE_ACCESS_WRITE
                                                           : XE_ACCESS_READ;
}

/* The most any committed page from @first to @last allows. */
static INLINE int xe_page_heap_most_access(const xe_page_heap *heap,
    uint32_t first, uint32_t last) {
  int most = XE_ACCESS_NONE;
  for (; first <= last && most != XE_ACCESS_WRITE; ++first) {
    uint64_t page = xe_page_at(heap, first);
    int access = xe_page_state(page) & XE_PAGE_COMMITTED
                     ? xe_protect_access(xe_page_protect(page))
                     : XE_ACCESS_NONE;
    if (access > most) most = access;
  }
  return most;
}

/* @size rounded up to whole @page_bytes, a power of two, and one page for
 * none. False when that is more than @limit bytes. */
static INLINE int xe_page_round(uint32_t size, uint32_t page_bytes,
    uint32_t limit, uint32_t *rounded) {
  uint64_t bytes = size ? ((uint64_t)size + page_bytes - 1) &
                              ~((uint64_t)page_bytes - 1)
                        : page_bytes;
  if (bytes > limit) return 0;
  *rounded = (uint32_t)bytes;
  return 1;
}

RETRO_BEGIN_DECLS

/* A heap of @page_count free pages, 1 to XE_PAGE_MAX. */
int xe_page_heap_init(xe_page_heap *heap, uint32_t page_count);
void xe_page_heap_free(xe_page_heap *heap);

/* Finds the free runs of a table that was filled in from outside. */
void xe_page_heap_rebuild(xe_page_heap *heap);

/* @count free pages in a row from a page that is a multiple of @stride, in
 * pages @low up to but not including @high; the last such place when
 * @top_down. False when there is none. */
int xe_page_heap_find(const xe_page_heap *heap, uint32_t count,
    uint32_t stride, uint32_t low, uint32_t high, int top_down,
    uint32_t *first);

/* Whether pages @first to @first + @count - 1 can be given @state: not when
 * they are only to be reserved and one is. Pages to be committed that are
 * not reserved yet are reserved with it, as @state then says. */
int xe_page_heap_can_place(const xe_page_heap *heap, uint32_t first,
    uint32_t count, uint32_t *state);

/* Gives them it. With XE_PAGE_RESERVED they become a region of their own. */
void xe_page_heap_place(xe_page_heap *heap, uint32_t first, uint32_t count,
    uint32_t protect, uint32_t state);

/* Frees the region that starts at @first and returns how many pages it was
 * made with, 0 when none starts there. */
uint32_t xe_page_heap_release(xe_page_heap *heap, uint32_t first);

/* Keeps the pages reserved. */
void xe_page_heap_decommit(xe_page_heap *heap, uint32_t first, uint32_t last);

/* Whether the pages are all committed, and of one region. */
int xe_page_heap_is_committed(const xe_page_heap *heap, uint32_t first,
    uint32_t last);
/* The same, and the protection of each is @protect already. */
int xe_page_heap_is_protected(const xe_page_heap *heap, uint32_t first,
    uint32_t last, uint32_t protect);
void xe_page_heap_protect(xe_page_heap *heap, uint32_t first, uint32_t last,
    uint32_t protect);

/* Pages from @first on that are as it is, up to @limit (at least 1). Not
 * for any thread if it is free. */
uint32_t xe_page_heap_alike(const xe_page_heap *heap, uint32_t first,
    uint32_t limit);

int xe_page_heap_is_free(const xe_page_heap *heap, uint32_t first,
    uint32_t last);

/* What all of the pages allow. */
int xe_page_heap_least_access(const xe_page_heap *heap, uint32_t first,
    uint32_t last);

RETRO_END_DECLS

#endif
