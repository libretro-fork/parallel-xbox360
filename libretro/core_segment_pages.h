/* A guest list of 4 KiB pages (MmLockAndMapSegmentArray): big-endian words,
 * the page in the upper 20 bits. Read where the guest left it, without a
 * copy. MSVC C89. */
#ifndef PARALLEL_XBOX360_SEGMENT_PAGES_H
#define PARALLEL_XBOX360_SEGMENT_PAGES_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <retro_inline.h>

/* The page of entry @index. */
static INLINE uint32_t xe_segment_page(const void *array, uint32_t index) {
  const unsigned char *word = (const unsigned char *)array + (size_t)index * 4;
  return (((uint32_t)word[0] << 24) | ((uint32_t)word[1] << 16) |
          ((uint32_t)word[2] << 8)) & 0xfffff000u;
}

/* Whether the @count pages are one run in order, each 4 KiB after the one
 * before: such a list maps as its first page. An empty list is not. */
static INLINE int xe_segment_pages_contiguous(const void *array, uint32_t count) {
  uint32_t first, i;
  if (!array || !count) return 0;
  first = xe_segment_page(array, 0);
  for (i = 1; i < count; ++i)
    if (xe_segment_page(array, i) != (uint32_t)(first + (i << 12))) return 0;
  return 1;
}

/* A mapping of pages that are not one run is a copy of them. This is what is
 * needed to put back what was changed in it: the pages, and unless it is only
 * read, what the copy's bytes were. Lists of them are the caller's to guard. */
typedef struct xe_segment_copy {
  struct xe_segment_copy *next;
  uint32_t address; /* of the copy, as the guest has it */
  uint32_t length;  /* 0 if it is only read */
  uint32_t page_count;
  uint32_t pages[1];
} xe_segment_copy;

static INLINE unsigned char *xe_segment_copy_original(xe_segment_copy *copy) {
  return (unsigned char *)(copy->pages + copy->page_count);
}

/* With the pages of @array. Null without memory. To be given to free(). */
static INLINE xe_segment_copy *xe_segment_copy_new(const void *array, uint32_t count,
    uint32_t length) {
  xe_segment_copy *const copy = (xe_segment_copy *)malloc(sizeof(*copy) +
      (size_t)count * sizeof(uint32_t) + length);
  uint32_t i;
  if (!copy) return NULL;
  copy->next = NULL;
  copy->address = 0;
  copy->length = length;
  copy->page_count = count;
  for (i = 0; i < count; ++i) copy->pages[i] = xe_segment_page(array, i);
  return copy;
}

/* Takes the one at @address out of the list, or is null. */
static INLINE xe_segment_copy *xe_segment_copy_take(xe_segment_copy **list,
    uint32_t address) {
  for (; *list; list = &(*list)->next) {
    xe_segment_copy *const copy = *list;
    if (copy->address != address) continue;
    *list = copy->next;
    return copy;
  }
  return NULL;
}

/* Gives @page the bytes of @now that are not as they @were. */
static INLINE void xe_segment_copy_changes(unsigned char *page,
    const unsigned char *now, const unsigned char *were, uint32_t size) {
  uint32_t i;
  for (i = 0; i < size; ++i)
    if (now[i] != were[i]) page[i] = now[i];
}
#endif
