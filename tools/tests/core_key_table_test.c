/* What a renderer made, by key: against a plain list, for keys of one word to
 * many, with values that must stay where they are. Also the views of a texture
 * and the ranges of resolves. */
#include "libretro/core_key_table.h"
#include "libretro/core_page_extents.h"
#include "libretro/core_view_list.h"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define PLAIN 3000

static struct { uint32_t name; uint64_t *value; uint64_t stamp; } plain[PLAIN];
static uint32_t count, seed = 1;
static uint32_t rnd(uint32_t below) {
  seed = seed * 1103515245u + 12345u;
  return (seed >> 8) % below;
}

/* Keys that differ in few bits, and in one word only. */
static void key_of(uint32_t name, uint32_t words, uint32_t *key) {
  uint32_t i;
  for (i = 0; i < words; ++i) key[i] = 0xA5000000u + i;
  key[name % words] ^= (name / words + 1) << 9;
}

static void check_all(const xe_key_table *t, uint32_t words, uint32_t value_words) {
  uint32_t i, j, cursor = 0, seen = 0, used = 0, key[XE_KEY_WORDS];
  uint64_t *value;
  CHECK(t->count == count);
  for (i = 0; i < count; ++i) {
    key_of(plain[i].name, words, key);
    CHECK(xe_key_find(t, key) == plain[i].value && !memcmp(xe_key_of(t, plain[i].value), key, words * 4));
    for (j = 0; j < value_words; ++j) CHECK(plain[i].value[j] == plain[i].stamp + j);
  }
  while ((value = (uint64_t *)xe_key_next(t, &cursor)) != NULL) { CHECK(value[0]); ++seen; }
  CHECK(seen == count);
  for (i = 0; i < t->place_count; ++i) used += t->places[i] != 0;
  CHECK(used == count && used * 2 <= t->place_count + 1);
}

static void keys(uint32_t words, uint32_t value_words) {
  static xe_key_table t;
  uint32_t step, i, j, key[XE_KEY_WORDS], blocks, used;
  uint64_t stamp = 1, *value;
  xe_key_table_init(&t, words * 4, value_words * 8);
  count = 0;
  key_of(1, words, key);
  CHECK(!xe_key_find(&t, key));
  for (step = 0; step < 40000; ++step) {
    const uint32_t name = rnd(PLAIN * 2 / 3);
    /* It fills in the first half, and is nearly emptied after. */
    const bool adding = rnd(100) < (step < 20000 ? 80u : 30u);
    key_of(name, words, key);
    for (i = 0; i < count && plain[i].name != name; ++i) {}
    value = (uint64_t *)xe_key_find(&t, key);
    CHECK(value == (i < count ? plain[i].value : NULL));
    if (adding && !value) {
      value = (uint64_t *)xe_key_add(&t, key);
      CHECK(value && !((size_t)value & 7));
      for (j = 0; j < value_words; ++j) { CHECK(!value[j]); value[j] = stamp + j; }
      plain[count].name = name; plain[count].value = value; plain[count++].stamp = stamp;
      stamp += value_words;
    } else if (!adding && value) {
      xe_key_remove(&t, value);
      CHECK(!xe_key_find(&t, key));
      plain[i] = plain[--count];
    }
    if (step % 1000 == 0) check_all(&t, words, value_words);
  }
  /* Taking out what the walk gives, every other one. */
  for (i = 0, j = 0; (value = (uint64_t *)xe_key_next(&t, &i)) != NULL; ++j) {
    uint32_t k;
    if (j & 1) continue;
    for (k = 0; plain[k].value != value; ++k) {}
    plain[k] = plain[--count];
    xe_key_remove(&t, value);
  }
  check_all(&t, words, value_words);
  /* No more memory for as many as there were. */
  used = t.used;
  for (blocks = 0; t.blocks[blocks]; ++blocks) {}
  CHECK(blocks == (used + XE_KEY_BLOCK - 1) / XE_KEY_BLOCK);
  for (i = PLAIN * 2; t.count < used; ++i) { key_of(i, words, key); CHECK(xe_key_add(&t, key)); }
  CHECK(t.used == used);
  xe_key_table_free(&t);
  CHECK(!t.count && !t.blocks[0] && !xe_key_find(&t, key));
  CHECK(xe_key_add(&t, key) && xe_key_find(&t, key));
  xe_key_table_free(&t);
}

/* A packed key that ends within a word, with other bytes behind it. */
static void odd_size(void) {
  static xe_key_table t;
  unsigned char key[60];
  uint32_t i;
  uint32_t *value;
  xe_key_table_init(&t, 58, 4);
  memset(key, 0x5A, sizeof(key));
  for (i = 0; i < 1000; ++i) {
    key[56] = (unsigned char)i; key[57] = (unsigned char)(i >> 8); key[58] = (unsigned char)(i * 3);
    CHECK(!xe_key_find(&t, key));
    value = (uint32_t *)xe_key_add(&t, key);
    CHECK(value != NULL);
    *value = i;
  }
  for (i = 0; i < 1000; ++i) {
    key[56] = (unsigned char)i; key[57] = (unsigned char)(i >> 8); key[58] = (unsigned char)(i * 5);
    value = (uint32_t *)xe_key_find(&t, key);
    CHECK(value && *value == i && !memcmp(xe_key_of(&t, value), key, 58));
  }
  xe_key_table_free(&t);
}

static void views(void) {
  static xe_view_list list;
  uint32_t i, j;
  CHECK(!xe_view_find(&list, 0));
  for (i = 0; i < 100; ++i) {
    CHECK(xe_view_add(&list, i * 7, ~(uint64_t)i) && list.count == i + 1 && !list.more == (i < XE_VIEWS_HERE));
    for (j = 0; j <= i; ++j) CHECK(xe_view_find(&list, j * 7)->handle == ~(uint64_t)j);
    CHECK(!xe_view_find(&list, i * 7 + 1));
  }
  xe_views_free(&list);
  CHECK(!list.count && !xe_view_find(&list, 0) && xe_view_add(&list, 0, 5));
  xe_views_free(&list);
}

static void extents(void) {
  static xe_page_extents e;
  static uint32_t lasts[1000]; /* + 1, by first */
  xe_page_extent taken;
  uint32_t step, i, first, last, cursor, there;
  for (step = 0; step < 200000; ++step) {
    first = rnd(1000); last = first + rnd(rnd(8) ? 20 : 400);
    if (rnd(3)) {
      xe_page_extents_add(&e, first, last);
      if (lasts[first] < last + 1) lasts[first] = last + 1;
    } else {
      cursor = 0;
      while (xe_page_extents_take(&e, first, last, &cursor, &taken)) {
        CHECK(taken.first <= last && taken.last >= first && lasts[taken.first] == taken.last + 1);
        lasts[taken.first] = 0;
      }
      for (i = 0; i <= last && i < 1000; ++i) CHECK(!lasts[i] || lasts[i] <= first);
    }
    if (step % 100) continue;
    for (i = 0, there = 0; i < 1000; ++i) there += lasts[i] != 0;
    CHECK(there == e.count);
  }
  e.count = 0;
  for (i = 0; i < XE_PAGE_EXTENTS; ++i) xe_page_extents_add(&e, i, i);
  xe_page_extents_add(&e, 5, 9);
  CHECK(e.count == XE_PAGE_EXTENTS && e.extents[5].last == 9);
  xe_page_extents_add(&e, 9999, 9999);
  CHECK(e.count == 1);
}

int main(void) {
  keys(1, 1);
  keys(2, 4);
  keys(4, 1);
  keys(12, 7);
  keys(16, 2);
  odd_size();
  views();
  extents();
  puts("made by key, views, extents: PASS");
  return 0;
}
