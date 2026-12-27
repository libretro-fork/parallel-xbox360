/* core_fifo.h, core_timer_heap.h, core_object_names.h and core_code_entries.h
 * against plain lists of the same things. */
#include "libretro/core_code_entries.h"
#include "libretro/core_fifo.h"
#include "libretro/core_object_names.h"
#include "libretro/core_timer_heap.h"

#include <stdio.h>

#define CHECK(x)                                                     \
  do {                                                               \
    if (!(x)) {                                                      \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);           \
      exit(1);                                                       \
    }                                                                \
  } while (0)

static uint32_t random_state = 1;

static uint32_t next_random(uint32_t limit) {
  random_state = random_state * 1664525u + 1013904223u;
  return (random_state >> 8) % limit;
}

typedef struct fifo_item {
  uint32_t key;
  unsigned char more[8];
} fifo_item;

static void fifos(void) {
  static fifo_item plain[4096];
  xe_fifo fifo;
  fifo_item item;
  uint32_t i, j, count = 0;
  xe_fifo_init(&fifo, sizeof(item));
  CHECK(!xe_fifo_pop(&fifo, &item) && !fifo.items);
  CHECK(!xe_fifo_find(&fifo, &item, 4));
  for (i = 0; i < 200000; ++i) {
    const uint32_t what = next_random((i / 5000) % 2 ? 3 : 6);
    if (what > 1 && count < 4096) {
      item.key = i;
      memset(item.more, (int)(i & 255), sizeof(item.more));
      plain[count++] = item;
      CHECK(xe_fifo_push(&fifo, &item));
    } else if (what == 1 && count) {
      j = next_random(count);
      CHECK(xe_fifo_find(&fifo, &plain[j].key, 4) == j);
      xe_fifo_remove(&fifo, j);
      memmove(&plain[j], &plain[j + 1], (--count - j) * sizeof(item));
    } else {
      CHECK(xe_fifo_pop(&fifo, &item) == (count != 0));
      if (count) {
        CHECK(!memcmp(&item, &plain[0], sizeof(item)));
        memmove(&plain[0], &plain[1], --count * sizeof(item));
      }
    }
    CHECK(fifo.count == count);
    if (!(i % 64))
      for (j = 0; j < count; ++j)
        CHECK(!memcmp(xe_fifo_at(&fifo, j), &plain[j], sizeof(item)));
  }
  xe_fifo_remove(&fifo, count);
  CHECK(fifo.count == count);
  xe_fifo_free(&fifo);
  CHECK(!fifo.count && fifo.item_size == sizeof(item));
}

typedef struct timer {
  int64_t due;
  uint32_t order;
  unsigned char in, done;
} timer;

static bool timer_done(void *item) {
  timer *t = (timer *)item;
  if (t->done) t->in = 0;
  return t->done != 0;
}

static void timers(void) {
  static timer all[600];
  xe_timer_heap heap;
  uint32_t i, j, order = 0;
  memset(&heap, 0, sizeof(heap));
  CHECK(!xe_timer_heap_pop(&heap));
  for (i = 0; i < 100000; ++i) {
    timer *t = &all[next_random(600)];
    if (!t->in && next_random(5)) {
      t->due = (int64_t)next_random(200) - 100;
      t->order = order++;
      t->in = 1;
      t->done = 0;
      CHECK(xe_timer_heap_push(&heap, t->due, t));
    } else if (!next_random(200)) {
      for (j = 0; j < 600; ++j) if (!next_random(3)) all[j].done = 1;
      xe_timer_heap_sweep(&heap, timer_done);
    } else {
      timer *first = NULL;
      for (j = 0; j < 600; ++j)
        if (all[j].in && (!first || all[j].due < first->due ||
                          (all[j].due == first->due &&
                           all[j].order < first->order)))
          first = &all[j];
      CHECK(!first || heap.entries[0].due == first->due);
      CHECK(xe_timer_heap_pop(&heap) == first);
      if (first) first->in = 0;
    }
  }
  xe_timer_heap_free(&heap);
}

static void names(void) {
  static xe_object_names names;
  static uint32_t plain[2000];
  char name[16];
  uint32_t i, j, length;
  CHECK(xe_object_names_add(&names, "", 0, 5));
  CHECK(xe_object_names_find(&names, "", 0) == 5);
  xe_object_names_close(&names, "", 0, 5, 0);
  CHECK(!xe_object_names_find(&names, "", 0));
  for (i = 0; i < 100000; ++i) {
    j = next_random(2000);
    length = (uint32_t)sprintf(name, i & 1 ? "Event%u" : "eVENT%u",
        (unsigned)j);
    CHECK(xe_object_names_find(&names, name, length) == plain[j]);
    switch (next_random(3)) {
      case 0:
        CHECK(xe_object_names_add(&names, name, length, i + 1) == !plain[j]);
        if (!plain[j]) plain[j] = i + 1;
        break;
      case 1:
        /* Not the one the name is for. */
        xe_object_names_close(&names, name, length, i + 200000, 0);
        if (plain[j]) {
          xe_object_names_close(&names, name, length, plain[j], i + 1);
          plain[j] = i + 1;
        }
        break;
      default:
        xe_object_names_close(&names, name, length, plain[j], 0);
        plain[j] = 0;
        break;
    }
  }
  xe_object_names_free(&names);
  for (j = 0; j < XE_OBJECT_NAME_CHAINS; ++j) CHECK(!names.chains[j]);
}

#define PLACES 3000

typedef struct seen_entries {
  uint32_t addresses[PLACES];
  uint32_t count;
} seen_entries;

static void see(void *context, xe_code_entry *entry) {
  seen_entries *seen = (seen_entries *)context;
  CHECK(seen->count < PLACES && entry->function == (void *)entry);
  seen->addresses[seen->count++] = entry->address;
}

static uint32_t place_address(uint32_t place) {
  /* Over several leaves, the last of them at the end of the addresses. */
  return place < 1000 ? 0x82000000u + place * 36
      : place < 2000 ? 0x823FC000u + (place - 1000) * 100
      : 0xFFFFFFFCu - (2999 - place) * 24;
}

static void code(void) {
  static xe_code_entries entries;
  static struct { xe_code_entry *entry; uint32_t end; } plain[PLACES];
  static seen_entries seen;
  uint32_t i, j, n, address, start, end;
  for (i = 0; i < 200000; ++i) {
    j = next_random(PLACES);
    address = place_address(j);
    CHECK(xe_code_entry_find(&entries, address) == plain[j].entry);
    CHECK(!xe_code_entry_find(&entries, address - 4));
    if (!plain[j].entry) {
      plain[j].entry = xe_code_entry_add(&entries, address);
      CHECK(plain[j].entry && plain[j].entry->address == address);
      CHECK(!plain[j].entry->function && !plain[j].entry->status);
      plain[j].end = 0;
    } else if (!plain[j].end) {
      end = address + next_random(next_random(50) ? 30 : 600) * 4;
      if (end < address) end = 0xFFFFFFFCu;
      plain[j].entry->function = plain[j].entry;
      CHECK(xe_code_entry_ready(&entries, plain[j].entry, end));
      CHECK(xe_code_entry_ready(&entries, plain[j].entry, end));
      plain[j].end = end;
    } else if (!next_random(8)) {
      xe_code_entry *gone = plain[j].entry;
      xe_code_entry_remove(&entries, address);
      xe_code_entry_remove(&entries, address);
      plain[j].entry = NULL;
      /* A compile that ends after it was taken out. */
      CHECK(xe_code_entry_ready(&entries, gone, address + 4));
      CHECK(!xe_code_entry_find(&entries, address));
    }
    if (!(i % 16)) {
      const bool take = !next_random(4);
      start = place_address(next_random(PLACES)) + next_random(200) - 100;
      end = start + next_random(next_random(20) ? 64 : 5000000);
      if (end < start) end = 0xFFFFFFFFu;
      seen.count = 0;
      xe_code_entries_in(&entries, start, end, take, see, &seen);
      n = 0;
      for (j = 0; j < PLACES; ++j) {
        address = place_address(j);
        if (!plain[j].entry || !plain[j].end || address > end ||
            plain[j].end < start) continue;
        CHECK(n < seen.count && seen.addresses[n] == address);
        ++n;
        if (take) plain[j].entry = NULL;
      }
      CHECK(n == seen.count);
    }
  }
  n = 0;
  for (j = 0; j < PLACES; ++j) n += plain[j].entry != NULL;
  CHECK(n == entries.count);
  xe_code_entries_in(&entries, 8, 4, true, see, &seen);
  xe_code_entries_free(&entries);
  CHECK(!xe_code_entry_find(&entries, 0x82000000u));
}

int main(void) {
  fifos();
  timers();
  names();
  code();
  printf("PASS: fifos, timers, object names and code entries as plain lists\n");
  return 0;
}
