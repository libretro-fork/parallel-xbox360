/* libretro/core_handle_table.h: the kernel's handle slots, checked against
 * a walk over the slots one at a time, and the per-object handle list. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Small, so that a run goes through seven growths. */
#define XE_HANDLE_TABLE_FIRST_CAPACITY 64
#include "libretro/core_handle_table.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

/* The table as it was before the bits: the free slot is found by looking at
 * each slot from the mark on, around the end, and the table doubles when
 * the walk comes back empty. */
#define MODEL_MAX 16384
static struct model {
  unsigned char used[MODEL_MAX];
  unsigned capacity;
  unsigned mark;
  int host;
} models[2];

static unsigned model_find(struct model *m) {
  unsigned slot = m->mark;
  unsigned scanned = 0;
  unsigned grown;
  while (scanned < m->capacity) {
    if (!m->used[slot]) return slot;
    ++scanned;
    slot = (slot + 1) % m->capacity;
    if (slot == 0 && m->host) {
      ++scanned;
      ++slot;
    }
  }
  grown = m->capacity * 2;
  if (grown < XE_HANDLE_TABLE_FIRST_CAPACITY)
    grown = XE_HANDLE_TABLE_FIRST_CAPACITY;
  m->mark = m->capacity;
  m->capacity = grown;
  return m->host ? ++m->mark : m->mark++;
}

static unsigned long rng_state = 12345;
static unsigned rng(unsigned n) {
  rng_state = rng_state * 1103515245ul + 12345ul;
  return (unsigned)((rng_state >> 8) & 0xFFFFFFul) % n;
}

/* Something at an address that the table takes. */
static unsigned char things[3 * XE_HANDLE_OBJECT_ALIGN];
#define thing (things[XE_HANDLE_OBJECT_ALIGN - \
    (uintptr_t)things % XE_HANDLE_OBJECT_ALIGN])

static void run_against_model(int host) {
  struct model *m = &models[host];
  xe_handle_table table;
  static unsigned live[MODEL_MAX];
  unsigned live_count = 0;
  unsigned long step;
  unsigned i, used_bits;
  memset(m, 0, sizeof(*m));
  m->host = host;
  xe_handle_table_init(&table, host);
  for (step = 0; step < 60000; ++step) {
    /* Mostly taking in the first two thirds, so the table grows, then an
     * even mix that keeps reusing what was given back. */
    int take = live_count == 0 ||
               (live_count < 7000 && rng(100) < (step < 40000 ? 62u : 50u));
    if (take) {
      unsigned slot = 0, expected = model_find(m);
      if (!xe_handle_table_find(&table, &slot)) {
        printf("FAIL: no memory at step %lu\n", step);
        ++failures;
        break;
      }
      if (slot != expected ||
          xe_handle_table_capacity(&table) != m->capacity) {
        printf("FAIL: %s step %lu: slot %u capacity %u, expected %u and %u\n",
               host ? "host" : "guest", step, slot,
               xe_handle_table_capacity(&table), expected,
               m->capacity);
        ++failures;
        break;
      }
      CHECK(!xe_handle_table_object(&table, slot));
      CHECK(xe_handle_table_set(&table, slot, &thing));
      CHECK(xe_handle_table_object(&table, slot) == &thing);
      m->used[slot] = 1;
      live[live_count++] = slot;
    } else {
      unsigned at = rng(live_count);
      unsigned slot = live[at];
      live[at] = live[--live_count];
      CHECK(xe_handle_table_take(&table, slot) == 0);
      CHECK(!xe_handle_table_object(&table, slot));
      m->used[slot] = 0;
    }
  }
  /* A host table never hands out slot 0, and the bits say what the slots
   * say. */
  if (host) CHECK(!xe_handle_table_object(&table, 0));
  used_bits = 0;
  for (i = 0; i < xe_handle_table_capacity(&table); ++i) {
    int bit = (table.used[i / 32] >> (i % 32)) & 1u;
    CHECK(bit == (xe_handle_table_object(&table, i) != NULL));
    CHECK(bit == m->used[i]);
    used_bits += (unsigned)bit;
  }
  CHECK(used_bits == live_count);
  CHECK(xe_handle_table_capacity(&table) >= 8192);
  xe_handle_table_free(&table);
  CHECK(!xe_handle_table_slot(&table, 1) && !table.used && !table.mark);
  CHECK(table.keeps_zero_free == host);
}

static void edges(void) {
  xe_handle_table table;
  unsigned slot = 99, i;
  xe_handle_table_init(&table, 0);
  /* Nothing is in an empty table, slot 0 included. */
  CHECK(!xe_handle_table_slot(&table, 0));
  CHECK(!xe_handle_table_object(&table, 0));
  CHECK(!xe_handle_table_set(&table, 0, &thing));
  CHECK(xe_handle_table_find(&table, &slot) && slot == 0);
  CHECK(xe_handle_table_capacity(&table) == XE_HANDLE_TABLE_FIRST_CAPACITY);
  /* The slot one past the end is not a slot. */
  CHECK(xe_handle_table_slot(&table, XE_HANDLE_TABLE_FIRST_CAPACITY - 1));
  CHECK(!xe_handle_table_slot(&table, XE_HANDLE_TABLE_FIRST_CAPACITY));
  CHECK(!xe_handle_table_object(&table, XE_HANDLE_TABLE_FIRST_CAPACITY));
  CHECK(!xe_handle_table_set(&table, XE_HANDLE_TABLE_FIRST_CAPACITY, &thing));
  CHECK(!xe_handle_table_slot(&table, 0xFFFFFFFFu));
  /* Found is not taken: the same slot until something is put in it. */
  CHECK(xe_handle_table_find(&table, &slot) && slot == 1);
  CHECK(xe_handle_table_find(&table, &slot) && slot == 1);
  /* Growing keeps what is there and zeroes the rest; a smaller size
   * changes nothing. */
  CHECK(xe_handle_table_set(&table, 5, &thing));
  xe_handle_table_slot(&table, 5)->ref_count = 3;
  CHECK(xe_handle_table_grow(&table, 1000));
  CHECK(xe_handle_table_capacity(&table) == 1024 && table.mark == 64);
  CHECK(xe_handle_table_object(&table, 5) == &thing);
  CHECK(xe_handle_table_slot(&table, 5)->ref_count == 3);
  for (i = 64; i < 1024; ++i) {
    if (xe_handle_table_object(&table, i) ||
        xe_handle_table_slot(&table, i)->ref_count) break;
  }
  CHECK(i == 1024);
  CHECK(xe_handle_table_grow(&table, 10) &&
      xe_handle_table_capacity(&table) == 1024);
  CHECK(xe_handle_table_find(&table, &slot) && slot == 64);
  /* With every slot from the mark up taken, the search comes around. */
  for (i = 64; i < 1024; ++i) xe_handle_table_set(&table, i, &thing);
  CHECK(xe_handle_table_find(&table, &slot) && slot == 0);
  xe_handle_table_free(&table);
}

static void handle_list(void) {
  xe_handle_list list;
  unsigned i;
  xe_handle_list_init(&list);
  CHECK(list.count == 0 && list.items == list.inline_items);
  /* The first few stay in the list itself. */
  for (i = 0; i < XE_HANDLE_LIST_INLINE; ++i) {
    CHECK(xe_handle_list_add(&list, 0xF8000000u + i * 4));
  }
  CHECK(list.items == list.inline_items);
  CHECK(list.count == XE_HANDLE_LIST_INLINE);
  /* One more moves them out, in order. */
  CHECK(xe_handle_list_add(&list, 0xF8000100u));
  CHECK(list.items != list.inline_items && list.count == 5);
  for (i = 0; i < XE_HANDLE_LIST_INLINE; ++i) {
    CHECK(list.items[i] == 0xF8000000u + i * 4);
  }
  CHECK(list.items[4] == 0xF8000100u);
  /* Removing keeps the order of the rest. */
  CHECK(!xe_handle_list_remove(&list, 0x1234));
  CHECK(xe_handle_list_remove(&list, 0xF8000004u));
  CHECK(list.count == 4 && list.items[0] == 0xF8000000u &&
        list.items[1] == 0xF8000008u && list.items[3] == 0xF8000100u);
  CHECK(xe_handle_list_remove(&list, 0xF8000100u) && list.count == 3);
  CHECK(xe_handle_list_remove(&list, 0xF8000000u) && list.count == 2);
  CHECK(list.items[0] == 0xF8000008u && list.items[1] == 0xF800000Cu);
  /* Sized for the caller to fill in. */
  CHECK(xe_handle_list_resize(&list, 100) && list.count == 100);
  for (i = 0; i < 100; ++i) list.items[i] = i;
  CHECK(xe_handle_list_resize(&list, 2) && list.count == 2);
  CHECK(list.items[1] == 1);
  xe_handle_list_free(&list);
  CHECK(list.count == 0 && list.items == list.inline_items);
  /* Emptied and filled again in place. */
  CHECK(xe_handle_list_add(&list, 7) && xe_handle_list_remove(&list, 7));
  CHECK(list.count == 0 && list.items == list.inline_items);
  xe_handle_list_free(&list);
}

/* References added by the count a title gives: up to the most a slot
 * counts and not past it, with the count left as it was. */
static void retains(void) {
  xe_handle_slot slot;
  retro_atomic_64_init(&slot.held, 0);
  slot.ref_count = 1;
  CHECK(xe_handle_slot_retain(&slot, 1) && slot.ref_count == 2);
  CHECK(xe_handle_slot_retain(&slot, 0) && slot.ref_count == 2);
  CHECK(xe_handle_slot_retain(&slot, 1000000) && slot.ref_count == 1000002);
  /* One too many, the largest number, and exactly what is left. */
  CHECK(!xe_handle_slot_retain(&slot, 0x7FFFFFFFu - 1000002u + 1u));
  CHECK(slot.ref_count == 1000002);
  CHECK(!xe_handle_slot_retain(&slot, 0xFFFFFFFFu));
  CHECK(!xe_handle_slot_retain(&slot, 0x80000000u));
  CHECK(slot.ref_count == 1000002);
  CHECK(xe_handle_slot_retain(&slot, 0x7FFFFFFFu - 1000002u));
  CHECK(slot.ref_count == XE_HANDLE_REFERENCES_MAX);
  CHECK(!xe_handle_slot_retain(&slot, 1));
  CHECK(xe_handle_slot_retain(&slot, 0));
  CHECK(slot.ref_count == XE_HANDLE_REFERENCES_MAX);
  /* From none. */
  slot.ref_count = 0;
  CHECK(xe_handle_slot_retain(&slot, 0x7FFFFFFFu));
  CHECK(slot.ref_count == XE_HANDLE_REFERENCES_MAX);
  slot.ref_count = 0;
  CHECK(!xe_handle_slot_retain(&slot, 0x80000000u) && slot.ref_count == 0);
  /* A count released below zero takes no more. */
  slot.ref_count = -1;
  CHECK(!xe_handle_slot_retain(&slot, 1) && slot.ref_count == -1);
  CHECK(!xe_handle_slot_retain(&slot, 0) && slot.ref_count == -1);
}

int main(void) {
  run_against_model(0);
  run_against_model(1);
  edges();
  handle_list();
  retains();
  if (failures) return 1;
  printf("PASS: handle slots handed out as a slot-by-slot walk would, "
         "through seven growths, and the handle list\n");
  return 0;
}
