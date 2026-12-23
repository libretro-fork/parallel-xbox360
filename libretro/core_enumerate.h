#ifndef XENIA_LIBRETRO_CORE_ENUMERATE_H_
#define XENIA_LIBRETRO_CORE_ENUMERATE_H_

#include <stddef.h>

#include <retro_inline.h>

/* An enumerator hands a title its items a batch at a time. Where it starts
 * and how many a batch holds are the title's numbers. */

/* How many items the next batch has: those left of @total from @current
 * on, and no more than @per_batch. None when @current is at or past the
 * end - a start past the last item is the title's to ask for, and leaves
 * nothing, not what a subtraction below zero comes to. */
static INLINE size_t xe_enum_take(size_t total, size_t current,
    size_t per_batch) {
  size_t left;
  if (current >= total) return 0;
  left = total - current;
  return left < per_batch ? left : per_batch;
}

/* Whether @bytes at @offset into a buffer lie inside the @room the buffer
 * has to the end of the address space. */
static INLINE int xe_enum_fits(size_t room, size_t offset, size_t bytes) {
  return offset <= room && bytes <= room - offset;
}

#endif /* XENIA_LIBRETRO_CORE_ENUMERATE_H_ */
