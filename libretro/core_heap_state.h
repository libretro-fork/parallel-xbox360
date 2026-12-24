/* Borrowed, bounded heap restore plans; algorithms are MSVC C89. */
#ifndef XE_CORE_HEAP_STATE_H
#define XE_CORE_HEAP_STATE_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <retro_inline.h>
#include "libretro/core_page_heap.h"
/* @entries is a saved page table, at any alignment; @data what its committed
 * pages held, one after another. */
typedef struct xe_heap_state {
  const unsigned char *entries,*data;
  size_t pages,page_bytes,data_bytes;
  int contents;
} xe_heap_state;
typedef struct xe_heap_run { uint32_t first,count; size_t offset,bytes; } xe_heap_run;
typedef struct xe_heap_scan { size_t page,offset; } xe_heap_scan;
static INLINE uint64_t xe_heap_state_page(const xe_heap_state *view,size_t i) {
  uint64_t page;
  memcpy(&page,view->entries+i*sizeof(page),sizeof(page));
  return page;
}
static INLINE int xe_heap_state_plan(xe_heap_state *out,const void *entries,
    size_t pages,size_t page_bytes,int contents) {
  xe_heap_state plan;
  size_t i;
  if(!out || !page_bytes || page_bytes>UINT32_MAX || pages>XE_PAGE_MAX ||
      (pages && !entries)) return 0;
  plan.entries=(const unsigned char*)entries;plan.data=NULL;
  plan.pages=pages;plan.page_bytes=page_bytes;
  plan.contents=contents!=0;plan.data_bytes=0;
  for(i=0;i<pages;++i) {
    uint64_t page=xe_heap_state_page(&plan,i);
    uint32_t base=xe_page_base(page),count=xe_page_region(page);
    if(page>>XE_PAGE_BITS || (xe_page_state(page) && (!count || base>i ||
        count>pages-base || i-base>=count))) return 0;
    if(plan.contents && (xe_page_state(page)&XE_PAGE_COMMITTED)) {
      if(page_bytes>SIZE_MAX-plan.data_bytes) return 0;
      plan.data_bytes+=page_bytes;
    }
  }
  *out=plan;return 1;
}
/* Only used after planning; entries remain immutable through replay. Native
 * commit byte counts are uint32, so even huge runs are split before overflow. */
static INLINE int xe_heap_state_next(const xe_heap_state *view,xe_heap_scan *scan,
    xe_heap_run *out) {
  size_t first,count,limit;
  if(!view || !scan || !out || !view->contents || scan->page>=view->pages) return 0;
  while(scan->page<view->pages && !(xe_page_state(
      xe_heap_state_page(view,scan->page))&XE_PAGE_COMMITTED)) ++scan->page;
  if(scan->page==view->pages) return 0;
  first=scan->page;count=0;limit=UINT32_MAX/view->page_bytes;
  do {
    ++scan->page;++count;
  } while(scan->page<view->pages && count<limit && (xe_page_state(
      xe_heap_state_page(view,scan->page))&XE_PAGE_COMMITTED));
  out->first=(uint32_t)first;out->count=(uint32_t)count;
  out->offset=scan->offset;out->bytes=count*view->page_bytes;
  scan->offset+=out->bytes;return 1;
}
#endif
