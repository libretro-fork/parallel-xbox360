/* Lookups in core_handle_table.h, core_code_entries.h and core_page_heap.h by
 * several threads while another one changes the tables: an object that is found
 * is not freed, a function that is ready is the one of its address, and a page
 * is as it was before a change or after it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rthreads/rthreads.h>

/* Small, so that it grows meanwhile. */
#define XE_HANDLE_TABLE_FIRST_CAPACITY 16
#include "libretro/core_code_entries.h"
#include "libretro/core_handle_table.h"
#include "libretro/core_page_heap.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define READERS 3
static retro_atomic_int_t stop, found;

static uint32_t next_random(uint32_t *state) {
  *state ^= *state << 13;
  *state ^= *state >> 17;
  *state ^= *state << 5;
  return *state;
}

static void run(void (*reader)(void *), void (*writer)(void)) {
  static uint32_t seeds[READERS];
  sthread_t *threads[READERS];
  int i;
  retro_atomic_int_init(&stop, 0);
  retro_atomic_int_init(&found, 0);
  for (i = 0; i < READERS; ++i) {
    seeds[i] = (uint32_t)i * 7919 + 1;
    CHECK((threads[i] = sthread_create(reader, &seeds[i])) != NULL);
  }
  writer();
  retro_atomic_store_release_int(&stop, 1);
  for (i = 0; i < READERS; ++i) sthread_join(threads[i]);
  CHECK(retro_atomic_load_acquire_int(&found) > 1000);
}

/* Objects, each with a count of references, and in memory of its own. */
typedef struct object {
  void *memory;
  retro_atomic_int_t references;
  int alive;
} object;

static xe_handle_table handles;
static retro_atomic_int_t objects;

static object *object_new(void) {
  unsigned char *memory =
      (unsigned char *)malloc(sizeof(object) + XE_HANDLE_OBJECT_ALIGN);
  object *o;
  CHECK(memory);
  o = (object *)(memory + XE_HANDLE_OBJECT_ALIGN -
      (uintptr_t)memory % XE_HANDLE_OBJECT_ALIGN);
  o->memory = memory;
  retro_atomic_int_init(&o->references, 1);
  o->alive = 1234;
  retro_atomic_fetch_add_int(&objects, 1);
  return o;
}

static void object_release(object *o) {
  CHECK(o->alive == 1234);
  if (retro_atomic_fetch_sub_int(&o->references, 1) != 1) return;
  o->alive = 0;
  free(o->memory);
  retro_atomic_fetch_sub_int(&objects, 1);
}

static void handle_reader(void *data) {
  uint32_t *seed = (uint32_t *)data;
  while (!retro_atomic_load_acquire_int(&stop)) {
    xe_handle_slot *slot =
        xe_handle_table_slot(&handles, next_random(seed) % 24);
    object *o = slot ? (object *)xe_handle_slot_borrow(slot) : NULL;
    if (!o) continue;
    CHECK(retro_atomic_fetch_add_int(&o->references, 1) > 0);
    if (!xe_handle_slot_return(slot, o)) object_release(o);
    CHECK(o->alive == 1234);
    object_release(o);
    retro_atomic_fetch_add_int(&found, 1);
  }
}

static void handle_take(unsigned slot) {
  object *o = (object *)xe_handle_table_object(&handles, slot);
  int lookups;
  retro_atomic_fetch_add_int(&o->references, (int)XE_HANDLE_LOOKUPS);
  lookups = xe_handle_table_take(&handles, slot);
  retro_atomic_fetch_sub_int(&o->references, (int)XE_HANDLE_LOOKUPS - lookups);
  object_release(o);
}

static void handle_writer(void) {
  uint32_t seed = 99, step;
  unsigned slot, i;
  for (step = 0; step < 300000; ++step) {
    slot = next_random(&seed) % 24;
    if (xe_handle_table_object(&handles, slot)) {
      object *o = (object *)xe_handle_table_object(&handles, slot);
      if (step % 4 == 0) {
        /* The same one again in the same place. */
        retro_atomic_fetch_add_int(&o->references, 1);
        handle_take(slot);
        CHECK(xe_handle_table_set(&handles, slot, o));
      } else {
        handle_take(slot);
      }
    } else if (xe_handle_table_find(&handles, &slot)) {
      CHECK(xe_handle_table_set(&handles, slot, object_new()));
    }
  }
  for (i = 0; i < xe_handle_table_capacity(&handles); ++i)
    if (xe_handle_table_object(&handles, i)) handle_take(i);
}

/* Functions. Those at every fourth address stay, and who misses one of them
 * finds it with the lock. */
#define PLACES 4096
static xe_code_entries entries;
static slock_t *lock;
static retro_atomic_int_t added;
static int functions[PLACES];

static void code_reader(void *data) {
  uint32_t *seed = (uint32_t *)data;
  while (!retro_atomic_load_acquire_int(&stop)) {
    const int there = retro_atomic_load_acquire_int(&added);
    const uint32_t place = next_random(seed) % PLACES;
    xe_code_entry *entry = xe_code_entry_find(&entries, place * 4);
    if (!entry && place % 4 == 0 && (int)place < there) {
      slock_lock(lock);
      entry = xe_code_entry_find(&entries, place * 4);
      slock_unlock(lock);
      CHECK(entry);
    }
    if (!entry) continue;
    CHECK(entry->address == place * 4);
    if (retro_atomic_load_acquire_int(&entry->status) == 2) {
      CHECK(entry->function == &functions[place]);
      retro_atomic_fetch_add_int(&found, 1);
    }
  }
}

static void code_writer(void) {
  uint32_t seed = 5, i, round;
  for (i = 0; i < PLACES * 8; ++i) {
    const uint32_t place = i < PLACES ? i : next_random(&seed) % PLACES;
    xe_code_entry *entry;
    slock_lock(lock);
    entry = xe_code_entry_find(&entries, place * 4);
    if (!entry) {
      CHECK((entry = xe_code_entry_add(&entries, place * 4)) != NULL);
      retro_atomic_store_release_int(&entry->status, 1);
      entry->function = &functions[place];
      CHECK(xe_code_entry_ready(&entries, entry, place * 4));
      retro_atomic_store_release_int(&entry->status, 2);
    } else if (place % 4) {
      xe_code_entry_remove(&entries, place * 4);
    }
    slock_unlock(lock);
    if (i < PLACES) retro_atomic_store_release_int(&added, (int)i + 1);
    for (round = 0; round < 50; ++round) next_random(&seed);
  }
}

static xe_page_heap heap;

static void page_reader(void *data) {
  uint32_t *seed = (uint32_t *)data;
  while (!retro_atomic_load_acquire_int(&stop)) {
    const uint32_t at = next_random(seed) % 64;
    const uint64_t page = xe_page_at(&heap, at);
    if (!page) continue;
    /* Regions are of 16 pages, made for reading. */
    CHECK(xe_page_base(page) == (at & ~15u) && xe_page_region(page) == 16);
    CHECK(xe_page_state(page) & XE_PAGE_RESERVED);
    CHECK(xe_page_protect(page) == 1 || xe_page_protect(page) == 3);
    retro_atomic_fetch_add_int(&found, 1);
  }
}

static void page_writer(void) {
  uint32_t seed = 3, i;
  for (i = 0; i < 200000; ++i) {
    const uint32_t first = next_random(&seed) % 4 * 16;
    if (!xe_page_at(&heap, first)) {
      xe_page_heap_place(&heap, first, 16, 1,
          XE_PAGE_RESERVED | XE_PAGE_COMMITTED);
    } else if (i % 3) {
      xe_page_heap_protect(&heap, first, first + 15, i & 1 ? 1 : 3);
    } else {
      CHECK(xe_page_heap_release(&heap, first) == 16);
    }
  }
}

int main(void) {
  retro_atomic_int_init(&objects, 0);
  xe_handle_table_init(&handles, 0);
  run(handle_reader, handle_writer);
  CHECK(!retro_atomic_load_acquire_int(&objects));
  CHECK(xe_handle_table_capacity(&handles) >= 32);
  xe_handle_table_free(&handles);

  CHECK((lock = slock_new()) != NULL);
  run(code_reader, code_writer);
  xe_code_entries_free(&entries);
  slock_free(lock);

  CHECK(xe_page_heap_init(&heap, 64));
  run(page_reader, page_writer);
  xe_page_heap_free(&heap);
  printf("Table lookups: what is found while the tables change is whole\n");
  return 0;
}
