#ifndef XENIA_LIBRETRO_CORE_HANDLE_TABLE_H_
#define XENIA_LIBRETRO_CORE_HANDLE_TABLE_H_

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>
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
 * What changes the table is for one thread at a time. An object is looked up by
 * any thread meanwhile, see xe_handle_slot_borrow: slots stay where they are. */

/* A power of two. A test may set a smaller one to go through many growths. */
#ifndef XE_HANDLE_TABLE_FIRST_CAPACITY
#define XE_HANDLE_TABLE_FIRST_CAPACITY (16 * 1024)
#endif
#define XE_HANDLE_TABLE_WORD_BITS 32

/* The object's address, which ends in zeroes, and in their place how many
 * threads are looking it up. */
#define XE_HANDLE_OBJECT_ALIGN 64
#define XE_HANDLE_LOOKUPS ((int64_t)XE_HANDLE_OBJECT_ALIGN - 1)

typedef struct xe_handle_slot {
  retro_atomic_64_t held;
  int ref_count;
} xe_handle_slot;

/* The first has XE_HANDLE_TABLE_FIRST_CAPACITY slots and each other one as many
 * as all before it. */
#define XE_HANDLE_TABLE_PARTS 18

typedef struct xe_handle_table {
  retro_atomic_ptr_t parts[XE_HANDLE_TABLE_PARTS];
  /* A set bit is a slot with an object. */
  unsigned *used;
  retro_atomic_int_t capacity;
  /* Where the search for a free slot starts. It moves when the table
   * grows, to the first slot of the new part. */
  unsigned mark;
  /* Slot 0 is never handed out: its handle would be the bare base value,
   * which does not read back as one of this table's handles. */
  int keeps_zero_free;
} xe_handle_table;

static INLINE void xe_handle_table_init(xe_handle_table *table,
    int keeps_zero_free) {
  int i;
  for (i = 0; i < XE_HANDLE_TABLE_PARTS; ++i)
    retro_atomic_ptr_init(&table->parts[i], NULL);
  table->used = NULL;
  retro_atomic_int_init(&table->capacity, 0);
  table->mark = 0;
  table->keeps_zero_free = keeps_zero_free;
}

/* Frees the slots. Whatever they pointed at is the caller's to release
 * first, and nobody looks up anything any more. */
static INLINE void xe_handle_table_free(xe_handle_table *table) {
  int i;
  for (i = 0; i < XE_HANDLE_TABLE_PARTS; ++i)
    free(retro_atomic_load_relaxed_ptr(&table->parts[i]));
  free(table->used);
  xe_handle_table_init(table, table->keeps_zero_free);
}

static INLINE size_t xe_handle_table_words(unsigned capacity) {
  return ((size_t)capacity + XE_HANDLE_TABLE_WORD_BITS - 1) /
         XE_HANDLE_TABLE_WORD_BITS;
}

static INLINE unsigned xe_handle_table_capacity(const xe_handle_table *table) {
  return (unsigned)retro_atomic_load_acquire_int(&table->capacity);
}

/* The slot, or NULL for one the table does not have. For any thread. */
static INLINE xe_handle_slot *xe_handle_table_slot(
    const xe_handle_table *table, unsigned slot) {
  unsigned part = 0, first = 0, end = XE_HANDLE_TABLE_FIRST_CAPACITY;
  if (slot >= xe_handle_table_capacity(table)) return NULL;
  for (; slot >= end; ++part) {
    first = end;
    end *= 2;
  }
  return (xe_handle_slot *)retro_atomic_load_acquire_ptr(
      &table->parts[part]) + (slot - first);
}

static INLINE void *xe_handle_slot_object(const xe_handle_slot *slot) {
  return (void *)(uintptr_t)(retro_atomic_load_acquire_64(&slot->held) &
      ~XE_HANDLE_LOOKUPS);
}

/* For any thread: the object, or NULL. It is not freed until it is given back
 * with xe_handle_slot_return, which is to be soon, and after the caller took a
 * reference to it. */
static INLINE void *xe_handle_slot_borrow(xe_handle_slot *slot) {
  for (;;) {
    const int64_t held = retro_atomic_load_acquire_64(&slot->held);
    if (!(held & ~XE_HANDLE_LOOKUPS)) return NULL;
    /* As many threads at once as there are numbers for are not met with. */
    if ((held & XE_HANDLE_LOOKUPS) != XE_HANDLE_LOOKUPS &&
        retro_atomic_cas_64(&slot->held, held, held + 1))
      return (void *)(uintptr_t)(held & ~XE_HANDLE_LOOKUPS);
  }
}

/* Returns 0 if the object was taken out meanwhile. Then the caller has one
 * reference to it more than he took, see xe_handle_table_take. */
static INLINE int xe_handle_slot_return(xe_handle_slot *slot,
    const void *object) {
  for (;;) {
    const int64_t held = retro_atomic_load_acquire_64(&slot->held);
    if ((held & ~XE_HANDLE_LOOKUPS) != (int64_t)(uintptr_t)object ||
        !(held & XE_HANDLE_LOOKUPS))
      return 0;
    if (retro_atomic_cas_64(&slot->held, held, held - 1)) return 1;
  }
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
  const xe_handle_slot *at = xe_handle_table_slot(table, slot);
  return at ? xe_handle_slot_object(at) : NULL;
}

/* Puts @object in the slot. The reference count is the caller's. Returns 0 for
 * a slot outside the table. */
static INLINE int xe_handle_table_set(xe_handle_table *table, unsigned slot,
    void *object) {
  xe_handle_slot *at = xe_handle_table_slot(table, slot);
  if (!at) return 0;
  table->used[slot / XE_HANDLE_TABLE_WORD_BITS] |=
      1u << (slot % XE_HANDLE_TABLE_WORD_BITS);
  retro_atomic_store_release_64(&at->held, (int64_t)(uintptr_t)object);
  return 1;
}

/* Empties the slot, which the table has. Returns how many threads are looking
 * the object up. Each of them finds that it has one of the XE_HANDLE_LOOKUPS
 * references that the caller added before this. He takes back the others. */
static INLINE int xe_handle_table_take(xe_handle_table *table, unsigned slot) {
  xe_handle_slot *at = xe_handle_table_slot(table, slot);
  int64_t held;
  do {
    held = retro_atomic_load_acquire_64(&at->held);
  } while (!retro_atomic_cas_64(&at->held, held, 0));
  table->used[slot / XE_HANDLE_TABLE_WORD_BITS] &=
      ~(1u << (slot % XE_HANDLE_TABLE_WORD_BITS));
  return (int)(held & XE_HANDLE_LOOKUPS);
}

/* Grows the table to @wanted slots or more, the new ones free with a count of
 * zero. A table is never made smaller: that returns 1 and changes nothing.
 * Returns 0 when there is no memory, and the table may have grown by less. */
static INLINE int xe_handle_table_grow(xe_handle_table *table,
    unsigned wanted) {
  const unsigned old = xe_handle_table_capacity(table);
  unsigned capacity = old, part = 0, end;
  for (end = XE_HANDLE_TABLE_FIRST_CAPACITY; end <= old; end *= 2) ++part;
  while (capacity < wanted) {
    const unsigned more = capacity ? capacity : XE_HANDLE_TABLE_FIRST_CAPACITY;
    const size_t words = xe_handle_table_words(capacity);
    unsigned *used;
    xe_handle_slot *slots;
    if (part == XE_HANDLE_TABLE_PARTS) return 0;
    used = (unsigned *)realloc(table->used,
        xe_handle_table_words(capacity + more) * sizeof(unsigned));
    if (!used) return 0;
    table->used = used;
    memset(used + words, 0,
        (xe_handle_table_words(capacity + more) - words) * sizeof(unsigned));
    slots = (xe_handle_slot *)calloc(more, sizeof(*slots));
    if (!slots) return 0;
    retro_atomic_store_release_ptr(&table->parts[part++], slots);
    capacity += more;
    table->mark = old;
    retro_atomic_store_release_int(&table->capacity, (int)capacity);
  }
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
  unsigned capacity = xe_handle_table_capacity(table);
  unsigned bottom = table->keeps_zero_free ? 1 : 0;
  unsigned mark = table->mark;
  unsigned slot;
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
  if (!xe_handle_table_grow(table, capacity + 1)) return 0;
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
