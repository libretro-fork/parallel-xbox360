/* A guest list of 4 KiB pages (MmLockAndMapSegmentArray): big-endian words,
 * the page in the upper 20 bits. Read where the guest left it, without a
 * copy. MSVC C89. */
#ifndef PARALLEL_XBOX360_SEGMENT_PAGES_H
#define PARALLEL_XBOX360_SEGMENT_PAGES_H
#include <stddef.h>
#include <stdint.h>

/* The page of entry @index. */
static uint32_t xe_segment_page(const void *array, uint32_t index) {
  const unsigned char *word = (const unsigned char *)array + (size_t)index * 4;
  return (((uint32_t)word[0] << 24) | ((uint32_t)word[1] << 16) |
          ((uint32_t)word[2] << 8)) & 0xfffff000u;
}

/* Whether the @count pages are one run in order, each 4 KiB after the one
 * before: such a list maps as its first page. An empty list is not. */
static int xe_segment_pages_contiguous(const void *array, uint32_t count) {
  uint32_t first, i;
  if (!array || !count) return 0;
  first = xe_segment_page(array, 0);
  for (i = 1; i < count; ++i)
    if (xe_segment_page(array, i) != (uint32_t)(first + (i << 12))) return 0;
  return 1;
}
#endif
