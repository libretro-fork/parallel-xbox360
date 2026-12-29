#ifndef XENIA_LIBRETRO_CORE_ENUMERATE_H_
#define XENIA_LIBRETRO_CORE_ENUMERATE_H_

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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

/* The items, all of @item_bytes, in one block. */
typedef struct xe_enum_items {
  uint8_t *items;
  size_t item_bytes, count, capacity;
  size_t current;   /* the first of the next batch */
  size_t per_batch;
} xe_enum_items;

static INLINE void xe_enum_init(xe_enum_items *e, size_t item_bytes,
    size_t per_batch, size_t current) {
  e->items = NULL;
  e->item_bytes = item_bytes;
  e->count = e->capacity = 0;
  e->current = current;
  e->per_batch = per_batch;
}

static INLINE void xe_enum_free(xe_enum_items *e) {
  free(e->items);
  e->items = NULL;
  e->count = e->capacity = 0;
}

/* Zeroes for one more, until the next is added. NULL without memory. */
static INLINE uint8_t *xe_enum_add(xe_enum_items *e) {
  uint8_t *item;
  if (!e->item_bytes) return NULL;
  if (e->count == e->capacity) {
    const size_t capacity = e->capacity ? e->capacity * 2 : 8;
    if (capacity > (size_t)-1 / 2 / e->item_bytes) return NULL;
    item = (uint8_t *)realloc(e->items, capacity * e->item_bytes);
    if (!item) return NULL;
    e->items = item;
    e->capacity = capacity;
  }
  item = e->items + e->count++ * e->item_bytes;
  memset(item, 0, e->item_bytes);
  return item;
}

/* The next batch, and how many it has, where a buffer of @room bytes has room
 * for it. NULL with a count of 0 at the end, and with one where it does not
 * fit, and then it is still the next. */
static INLINE const uint8_t *xe_enum_batch(xe_enum_items *e, size_t room,
    size_t *count) {
  const uint8_t *batch;
  *count = xe_enum_take(e->count, e->current, e->per_batch);
  if (!*count || *count > room / e->item_bytes) return NULL;
  batch = e->items + e->current * e->item_bytes;
  e->current += *count;
  return batch;
}

#endif /* XENIA_LIBRETRO_CORE_ENUMERATE_H_ */
