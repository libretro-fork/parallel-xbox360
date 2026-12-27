/* Things of one size, first in first out, in a ring that takes memory only
 * when there is something in it and keeps what it took. No locking. */
#ifndef XE_CORE_FIFO_H
#define XE_CORE_FIFO_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

typedef struct xe_fifo {
  unsigned char *items;
  uint32_t item_size;
  uint32_t capacity; /* a power of two, or 0 */
  uint32_t first;
  uint32_t count;
} xe_fifo;

static INLINE void xe_fifo_init(xe_fifo *fifo, uint32_t item_size) {
  memset(fifo, 0, sizeof(*fifo));
  fifo->item_size = item_size;
}

static INLINE void xe_fifo_free(xe_fifo *fifo) {
  free(fifo->items);
  xe_fifo_init(fifo, fifo->item_size);
}

/* The one with @index before it. */
static INLINE void *xe_fifo_at(const xe_fifo *fifo, uint32_t index) {
  return fifo->items + (size_t)((fifo->first + index) & (fifo->capacity - 1)) *
      fifo->item_size;
}

/* False without memory for it. */
static INLINE bool xe_fifo_push(xe_fifo *fifo, const void *item) {
  if (fifo->count == fifo->capacity) {
    const uint32_t capacity = fifo->capacity ? fifo->capacity * 2 : 4;
    const uint32_t to_end = fifo->capacity - fifo->first;
    unsigned char *items;
    if (fifo->capacity >= 0x40000000u ||
        (size_t)capacity > (size_t)-1 / fifo->item_size) return false;
    items = (unsigned char *)malloc((size_t)capacity * fifo->item_size);
    if (!items) return false;
    if (fifo->count) {
      memcpy(items, fifo->items + (size_t)fifo->first * fifo->item_size,
          (size_t)to_end * fifo->item_size);
      memcpy(items + (size_t)to_end * fifo->item_size, fifo->items,
          (size_t)fifo->first * fifo->item_size);
    }
    free(fifo->items);
    fifo->items = items;
    fifo->capacity = capacity;
    fifo->first = 0;
  }
  memcpy(xe_fifo_at(fifo, fifo->count), item, fifo->item_size);
  ++fifo->count;
  return true;
}

/* False if there is none. @item may be null. */
static INLINE bool xe_fifo_pop(xe_fifo *fifo, void *item) {
  if (!fifo->count) return false;
  if (item) memcpy(item, xe_fifo_at(fifo, 0), fifo->item_size);
  fifo->first = (fifo->first + 1) & (fifo->capacity - 1);
  --fifo->count;
  return true;
}

/* The others keep their order. */
static INLINE void xe_fifo_remove(xe_fifo *fifo, uint32_t index) {
  if (index >= fifo->count) return;
  for (; index; --index)
    memcpy(xe_fifo_at(fifo, index), xe_fifo_at(fifo, index - 1),
        fifo->item_size);
  xe_fifo_pop(fifo, NULL);
}

/* The index of the first that begins with the @size bytes, or the count. */
static INLINE uint32_t xe_fifo_find(const xe_fifo *fifo, const void *start,
    uint32_t size) {
  uint32_t i;
  for (i = 0; i < fifo->count; ++i)
    if (!memcmp(xe_fifo_at(fifo, i), start, size)) break;
  return i;
}

#endif
