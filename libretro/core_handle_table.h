#ifndef XENIA_LIBRETRO_CORE_HANDLE_TABLE_H_
#define XENIA_LIBRETRO_CORE_HANDLE_TABLE_H_

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>

/* The kernel's handle slots and the list of handles an object goes by.
 *
 * A table is an array of slots, each an object pointer and the handle's own
 * reference count, with a bit per slot that says whether the slot holds an
 * object. The bits are what a new handle is found with: the slot handed out
 * is the first free one at or after the table's mark and, failing that, the
 * first free one from the bottom, which is the order a walk over the slots
 * themselves would find them in, a word of slots at a time.
 *
 * No locking: the caller holds whatever lock guards the table. */

/* A test may set a smaller first size to go through many growths. */
#ifndef XE_HANDLE_TABLE_FIRST_CAPACITY
#define XE_HANDLE_TABLE_FIRST_CAPACITY (16 * 1024)
#endif
#define XE_HANDLE_TABLE_WORD_BITS 32

typedef struct xe_handle_slot {
  void *object;
  int ref_count;
} xe_handle_slot;

typedef struct xe_handle_table {
  xe_handle_slot *slots;
  /* A set bit is a slot with an object. */
  unsigned *used;
  unsigned capacity;
  /* Where the search for a free slot starts. It moves when the table
   * grows, to the first slot of the new part. */
  unsigned mark;
  /* Slot 0 is never handed out: its handle would be the bare base value,
   * which does not read back as one of this table's handles. */
  int keeps_zero_free;
} xe_handle_table;

static INLINE void xe_handle_table_init(xe_handle_table *table,
    int keeps_zero_free) {
  table->slots = NULL;
  table->used = NULL;
  table->capacity = 0;
  table->mark = 0;
  table->keeps_zero_free = keeps_zero_free;
}

/* Frees the slots. Whatever they pointed at is the caller's to release
 * first. */
static INLINE void xe_handle_table_free(xe_handle_table *table) {
  free(table->slots);
  free(table->used);
  xe_handle_table_init(table, table->keeps_zero_free);
}

static INLINE size_t xe_handle_table_words(unsigned capacity) {
  return ((size_t)capacity + XE_HANDLE_TABLE_WORD_BITS - 1) /
         XE_HANDLE_TABLE_WORD_BITS;
}

/* The slot, or NULL for one the table does not have. */
static INLINE xe_handle_slot *xe_handle_table_slot(
    const xe_handle_table *table, unsigned slot) {
  return slot < table->capacity ? &table->slots[slot] : NULL;
}

/* The most references a slot counts. */
#define XE_HANDLE_REFERENCES_MAX 0x7FFFFFFF

/* Adds @count references to the slot's. A title asks for them one at a
 * time or, for an object it inserts, as many at once as it says. Returns 0,
 * with the count as it was, when it would pass XE_HANDLE_REFERENCES_MAX or
 * the slot's count is already below zero. */
static INLINE int xe_handle_slot_retain(xe_handle_slot *slot,
    unsigned count) {
  if (slot->ref_count < 0) return 0;
  if (count > (unsigned)XE_HANDLE_REFERENCES_MAX - (unsigned)slot->ref_count)
    return 0;
  slot->ref_count += (int)count;
  return 1;
}

/* The object in the slot, NULL for a free slot or one outside the table. */
static INLINE void *xe_handle_table_object(const xe_handle_table *table,
    unsigned slot) {
  return slot < table->capacity ? table->slots[slot].object : NULL;
}

/* Puts @object in the slot, or empties it with NULL. The reference count is
 * the caller's. Returns 0 for a slot outside the table. */
static INLINE int xe_handle_table_set(xe_handle_table *table, unsigned slot,
    void *object) {
  unsigned bit;
  if (slot >= table->capacity) return 0;
  bit = 1u << (slot % XE_HANDLE_TABLE_WORD_BITS);
  table->slots[slot].object = object;
  if (object)
    table->used[slot / XE_HANDLE_TABLE_WORD_BITS] |= bit;
  else
    table->used[slot / XE_HANDLE_TABLE_WORD_BITS] &= ~bit;
  return 1;
}

/* Grows the table to @capacity slots, the new ones free with a count of
 * zero. A table is never made smaller: that returns 1 and changes nothing.
 * Returns 0 when there is no memory, with the table as it was. */
static INLINE int xe_handle_table_grow(xe_handle_table *table,
    unsigned capacity) {
  xe_handle_slot *slots;
  unsigned *used;
  size_t old_words, new_words;
  if (capacity <= table->capacity) return 1;
  if (capacity > (unsigned)-1 / sizeof(xe_handle_slot)) return 0;
  old_words = xe_handle_table_words(table->capacity);
  new_words = xe_handle_table_words(capacity);
  slots = (xe_handle_slot *)realloc(table->slots,
      (size_t)capacity * sizeof(xe_handle_slot));
  if (!slots) return 0;
  table->slots = slots;
  used = (unsigned *)realloc(table->used, new_words * sizeof(unsigned));
  if (!used) return 0;
  table->used = used;
  memset(slots + table->capacity, 0,
      (size_t)(capacity - table->capacity) * sizeof(xe_handle_slot));
  memset(used + old_words, 0, (new_words - old_words) * sizeof(unsigned));
  table->mark = table->capacity;
  table->capacity = capacity;
  return 1;
}

/* The first free slot in [from, to), or @to when all are taken. */
static INLINE unsigned xe_handle_table_first_free(
    const xe_handle_table *table, unsigned from, unsigned to) {
  unsigned slot = from;
  while (slot < to) {
    unsigned shift = slot % XE_HANDLE_TABLE_WORD_BITS;
    /* The free slots of this word from @slot up, as set bits. */
    unsigned free_bits =
        (~table->used[slot / XE_HANDLE_TABLE_WORD_BITS] & 0xFFFFFFFFu) >>
        shift;
    if (free_bits) {
      while (!(free_bits & 1u)) {
        free_bits >>= 1;
        ++slot;
      }
      return slot < to ? slot : to;
    }
    slot += XE_HANDLE_TABLE_WORD_BITS - shift;
  }
  return to;
}

/* A free slot for a new handle, growing the table when it has none: to
 * XE_HANDLE_TABLE_FIRST_CAPACITY slots at first and to twice its size after
 * that. The slot is still free on return; xe_handle_table_set takes it.
 * Returns 0 when there is no memory. */
static INLINE int xe_handle_table_find(xe_handle_table *table,
    unsigned *out_slot) {
  unsigned capacity = table->capacity;
  unsigned bottom = table->keeps_zero_free ? 1 : 0;
  unsigned mark = table->mark;
  unsigned slot, grown;
  if (mark < bottom) mark = bottom;
  if (mark < capacity) {
    slot = xe_handle_table_first_free(table, mark, capacity);
    if (slot < capacity) {
      *out_slot = slot;
      return 1;
    }
  }
  if (mark > capacity) mark = capacity;
  slot = xe_handle_table_first_free(table, bottom, mark);
  if (slot < mark) {
    *out_slot = slot;
    return 1;
  }
  if (capacity > (unsigned)-1 / 2) return 0;
  grown = capacity * 2;
  if (grown < XE_HANDLE_TABLE_FIRST_CAPACITY)
    grown = XE_HANDLE_TABLE_FIRST_CAPACITY;
  if (!xe_handle_table_grow(table, grown)) return 0;
  /* The first slot of the new part, or the one after it in a table that
   * keeps slot 0 free, where the new part may start at slot 0. The mark
   * ends up one past the first new slot either way. */
  slot = table->mark;
  if (table->keeps_zero_free) ++slot;
  table->mark = slot + (table->keeps_zero_free ? 0 : 1);
  *out_slot = slot;
  return 1;
}

/* The handles an object goes by: nearly always one, so the first few live
 * in the object itself. */

#define XE_HANDLE_LIST_INLINE 4

typedef struct xe_handle_list {
  unsigned *items;
  unsigned count;
  unsigned capacity;
  unsigned inline_items[XE_HANDLE_LIST_INLINE];
} xe_handle_list;

static INLINE void xe_handle_list_init(xe_handle_list *list) {
  list->items = list->inline_items;
  list->count = 0;
  list->capacity = XE_HANDLE_LIST_INLINE;
}

static INLINE void xe_handle_list_free(xe_handle_list *list) {
  if (list->items != list->inline_items) free(list->items);
  xe_handle_list_init(list);
}

/* Room for @count handles in all. Returns 0 when there is no memory. */
static INLINE int xe_handle_list_reserve(xe_handle_list *list,
    unsigned count) {
  unsigned capacity = list->capacity;
  unsigned *items;
  if (count <= capacity) return 1;
  if (count > (unsigned)-1 / sizeof(unsigned)) return 0;
  while (capacity < count) {
    if (capacity > (unsigned)-1 / 2) {
      capacity = count;
      break;
    }
    capacity *= 2;
  }
  if (capacity > (unsigned)-1 / sizeof(unsigned)) capacity = count;
  if (list->items == list->inline_items) {
    items = (unsigned *)malloc((size_t)capacity * sizeof(unsigned));
    if (!items) return 0;
    memcpy(items, list->inline_items, list->count * sizeof(unsigned));
  } else {
    items = (unsigned *)realloc(list->items,
        (size_t)capacity * sizeof(unsigned));
    if (!items) return 0;
  }
  list->items = items;
  list->capacity = capacity;
  return 1;
}

static INLINE int xe_handle_list_add(xe_handle_list *list, unsigned handle) {
  if (list->count == list->capacity &&
      !xe_handle_list_reserve(list, list->count + 1))
    return 0;
  list->items[list->count++] = handle;
  return 1;
}

/* Takes the first @handle out, keeping the order of the rest. Returns 0
 * when the list does not have it. */
static INLINE int xe_handle_list_remove(xe_handle_list *list,
    unsigned handle) {
  unsigned i;
  for (i = 0; i < list->count; ++i) {
    if (list->items[i] != handle) continue;
    memmove(&list->items[i], &list->items[i + 1],
        (list->count - i - 1) * sizeof(unsigned));
    --list->count;
    return 1;
  }
  return 0;
}

/* Makes the list @count handles long for the caller to fill in. */
static INLINE int xe_handle_list_resize(xe_handle_list *list,
    unsigned count) {
  if (!xe_handle_list_reserve(list, count)) return 0;
  list->count = count;
  return 1;
}

#endif /* XENIA_LIBRETRO_CORE_HANDLE_TABLE_H_ */
