/* core_gpd.h against a plain list of the same entries, with every file it
 * writes checked and read back, and core_spa.h on a file cut and bent. */
#include "libretro/core_gpd.h"
#include "libretro/core_spa.h"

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

#define SECTIONS 3
#define IDS 40

typedef struct plain_entry {
  uint8_t data[70];
  uint32_t size;
  int in;
} plain_entry;

static plain_entry plain[SECTIONS][IDS];

/* All that is in it, no two of its parts over each other. */
static void compare(const xe_gpd *g) {
  static uint8_t taken[1 << 20];
  uint32_t i, j, k, count = 0;
  const xe_gpd_gap *end = &g->gaps[g->gap_count - 1];
  CHECK(g->gap_count && end->offset + end->size == 0xFFFFFFFFu);
  CHECK(end->offset <= sizeof(taken));
  memset(taken, 0, end->offset);
  for (i = 0; i < SECTIONS; ++i)
    for (j = 0; j < IDS; ++j) {
      const xe_gpd_entry *entry = xe_gpd_find(g, i, j);
      CHECK(!entry == !plain[i][j].in);
      if (!entry) continue;
      ++count;
      CHECK(entry->size == plain[i][j].size);
      CHECK(!memcmp(entry->data, plain[i][j].data, entry->size));
      CHECK(entry->offset + entry->size <= end->offset);
      for (k = 0; k < entry->size; ++k) CHECK(!taken[entry->offset + k]++);
    }
  CHECK(count == g->count);
  for (i = 0; i + 1 < g->gap_count; ++i)
    for (k = 0; k < g->gaps[i].size; ++k)
      CHECK(!taken[g->gaps[i].offset + k]++);
  for (k = 0; k < end->offset; ++k) CHECK(taken[k] == 1);
}

static void gpds(void) {
  xe_gpd g;
  uint32_t i, j, k, round, cursor, seen;
  uint8_t *file, *data;
  size_t size;
  CHECK(xe_gpd_new(&g) && !g.changed);
  for (round = 0; round < 30000; ++round) {
    plain_entry *entry;
    i = next_random(SECTIONS);
    j = next_random(round < 500 ? 10 : IDS);
    entry = &plain[i][j];
    entry->size = next_random(4) ? next_random(70) : 24;
    entry->in = 1;
    for (k = 0; k < entry->size; ++k)
      entry->data[k] = (uint8_t)next_random(256);
    data = xe_gpd_put(&g, i, j, entry->size);
    CHECK(data && g.changed);
    for (k = 0; k < entry->size; ++k) CHECK(!data[k]);
    if (entry->size) memcpy(data, entry->data, entry->size);
    if (round % 100) continue;
    compare(&g);
    file = xe_gpd_save(&g, &size);
    CHECK(file);
    xe_gpd_free(&g);
    CHECK(xe_gpd_load(&g, file, size) && !g.changed);
    compare(&g);
    for (k = 1; k < g.count; ++k)
      CHECK(g.entries[k - 1].section < g.entries[k].section ||
            g.entries[k - 1].id < g.entries[k].id);
  }
  /* What a console keeps for its server is not of the section. */
  CHECK(xe_gpd_put(&g, 1, (uint64_t)1 << 32, 30));
  CHECK(xe_gpd_put(&g, 1, (uint64_t)2 << 32, 30));
  for (k = cursor = seen = 0; k < IDS; ++k)
    seen += plain[1][k].in && plain[1][k].size >= 20;
  while (xe_gpd_next(&g, 1, 20, &cursor)) --seen;
  CHECK(!seen);
  /* No room below 4 GB. */
  k = g.count;
  CHECK(!xe_gpd_put(&g, 1, 1000, 0xFFFFFFFFu) && g.count == k);
  xe_gpd_free(&g);
  /* One that did not load. */
  file = (uint8_t *)calloc(1, 64);
  CHECK(!xe_gpd_load(&g, file, 64) && !g.gap_count);
  CHECK(xe_gpd_put(&g, 5, 7, 3));
  file = xe_gpd_save(&g, &size);
  xe_gpd_free(&g);
  CHECK(file && xe_gpd_load(&g, file, size) && xe_gpd_find(&g, 5, 7));
  CHECK(xe_gpd_find(&g, 5, 7)->size == 3 && !xe_gpd_find(&g, 5, 8));
  xe_gpd_free(&g);
}

static uint8_t spa_file[400];
static size_t spa_size;

static void add(const void *bytes, size_t count) {
  memcpy(spa_file + spa_size, bytes, count);
  spa_size += count;
}

static void row(uint32_t section, uint32_t id, uint32_t offset,
    uint32_t size) {
  uint8_t bytes[18];
  memset(bytes, 0, sizeof(bytes));
  bytes[1] = (uint8_t)section;
  xe_gpd_put32_(bytes + 6, id);
  xe_gpd_put32_(bytes + 10, offset);
  xe_gpd_put32_(bytes + 14, size);
  add(bytes, sizeof(bytes));
}

static uint32_t read_all(const uint8_t *file, size_t size) {
  xe_spa spa;
  uint32_t count = 0, length = 0, sum = 0, i;
  const uint8_t *records;
  const char *text;
  xe_spa_open(&spa, file, size);
  records = xe_spa_table(&spa, 0x58414348u, 0x58414348u, false, 4, &count);
  CHECK(!records == !count);
  for (i = 0; i < count * 4; ++i) sum += records[i];
  text = xe_spa_string(&spa, 1, 5, &length);
  for (i = 0; text && i < length; ++i) sum += (uint8_t)text[i];
  records = xe_spa_entry(&spa, XE_SPA_IMAGE, 9, &length);
  for (i = 0; records && i < length; ++i) sum += records[i];
  return sum;
}

static void spas(void) {
  xe_spa spa;
  uint32_t length, count;
  const uint8_t *found;
  size_t i;
  /* Seven achievements in the count and two and a half in the file, and
   * strings 5, 6 and once more 5 of the four there should be. */
  static const uint8_t achievements[] = {'X', 'A', 'C', 'H', 0, 0, 0, 1, 0, 0,
      0, 0, 0, 7, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9};
  static const uint8_t strings[] = {'X', 'S', 'T', 'R', 0, 0, 0, 1, 0, 0, 0,
      0, 0, 4, 0, 5, 0, 3, 'o', 'l', 'd', 0, 6, 0, 1, 'x', 0, 5, 0, 2, 'O',
      'K', 0, 5, 0xFF, 0xFF, 'z'};
  uint8_t head[24];
  xe_gpd_put32_(head, XE_XDBF_MAGIC);
  xe_gpd_put32_(head + 4, 0x10000);
  xe_gpd_put32_(head + 8, 5);
  xe_gpd_put32_(head + 12, 4);
  xe_gpd_put32_(head + 16, 0);
  xe_gpd_put32_(head + 20, 0);
  add(head, sizeof(head));
  row(1, 0x58414348u, 0, sizeof(achievements));
  row(2, 9, 0xFFFFFFF0u, 0x20); /* not in the file, but the next is */
  row(2, 9, sizeof(achievements) + sizeof(strings), 3);
  row(3, 1, sizeof(achievements), sizeof(strings));
  row(2, 10, 0, 3); /* a row that is not in use */
  add(achievements, sizeof(achievements));
  add(strings, sizeof(strings));
  add("\1\2\3", 3);
  CHECK(xe_spa_open(&spa, spa_file, spa_size));
  found = xe_spa_table(&spa, 0x58414348u, 0x58414348u, false, 4, &count);
  CHECK(found && count == 2 && found[7] == 8);
  CHECK(!xe_spa_table(&spa, 0x58414348u, 0x58414349u, false, 4, &count));
  CHECK(!count);
  CHECK(!memcmp(xe_spa_string(&spa, 1, 5, &length), "OK", 2) && length == 2);
  CHECK(!xe_spa_string(&spa, 1, 7, &length));
  CHECK(!xe_spa_string(&spa, 2, 5, &length));
  found = xe_spa_entry(&spa, XE_SPA_IMAGE, 9, &length);
  CHECK(found && length == 3 && found[2] == 3);
  CHECK(!xe_spa_entry(&spa, XE_SPA_IMAGE, 10, &length));
  /* Cut anywhere and with any byte of it another, in memory of that size. */
  for (i = 0; i <= spa_size; ++i) {
    uint8_t *cut = (uint8_t *)malloc(i ? i : 1);
    memcpy(cut, spa_file, i);
    read_all(cut, i);
    free(cut);
  }
  for (i = 0; i < spa_size * 8; ++i) {
    uint8_t *bent = (uint8_t *)malloc(spa_size);
    memcpy(bent, spa_file, spa_size);
    bent[i / 8] ^= (uint8_t)(1u << (i % 8));
    read_all(bent, spa_size);
    free(bent);
  }
}

int main(void) {
  gpds();
  spas();
  printf("PASS: a profile's and a title's files as plain lists\n");
  return 0;
}
