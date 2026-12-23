/* libretro/core_gdfx.h: the Xbox disc file system read from memory, on
 * tables built here, sound and damaged. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_gdfx.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static unsigned long seed = 4242;
static unsigned next(unsigned n) {
  seed = seed * 1103515245ul + 12345ul;
  return (unsigned)((seed >> 16) & 0x7fff) % n;
}

static uint32_t stack[XE_GDFX_WALK_STACK_MAX];

static void put16(uint8_t *p, unsigned v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, unsigned long v) {
  put16(p, (unsigned)(v & 0xFFFF));
  put16(p + 2, (unsigned)(v >> 16));
}

static void put_entry(uint8_t *table, unsigned ordinal, unsigned left,
    unsigned right, unsigned long sector, unsigned long length,
    unsigned attributes, const char *name) {
  uint8_t *p = table + ordinal * 4;
  put16(p, left);
  put16(p + 2, right);
  put32(p + 4, sector);
  put32(p + 8, length);
  p[12] = (uint8_t)attributes;
  p[13] = (uint8_t)strlen(name);
  memcpy(p + 14, name, strlen(name));
}

/* The names a walk gives, joined by commas; -1 if it ended as damaged. */
static int walked(const uint8_t *table, size_t size, size_t capacity,
    char *names, size_t room) {
  xe_gdfx_walk walk;
  xe_gdfx_entry entry;
  size_t at = 0;
  int count = 0;
  xe_gdfx_walk_init(&walk, table, size, stack, capacity);
  while (xe_gdfx_walk_next(&walk, &entry)) {
    if (at + entry.name_length + 2 > room) return -2;
    memcpy(names + at, entry.name, entry.name_length);
    at += entry.name_length;
    names[at++] = ',';
    ++count;
  }
  names[at] = 0;
  /* Over is over. */
  if (xe_gdfx_walk_next(&walk, &entry)) return -3;
  return walk.damaged ? -1 : count;
}

static void test_layout(void) {
  static uint8_t image[0xFB20 + 40 * XE_GDFX_SECTOR];
  xe_gdfx_partition partition;
  size_t at = 0xFB20 + 32 * XE_GDFX_SECTOR;

  CHECK(xe_gdfx_padded_ordinal(0) == 0);
  CHECK(xe_gdfx_padded_ordinal(512) == 0);
  CHECK(xe_gdfx_padded_ordinal(1) == 512);
  CHECK(xe_gdfx_padded_ordinal(511) == 512);
  CHECK(xe_gdfx_padded_ordinal(513) == 1024);

  CHECK(!xe_gdfx_find_partition(image, sizeof(image), &partition));
  memcpy(image + at, XE_GDFX_MAGIC, XE_GDFX_MAGIC_SIZE);
  put32(image + at + 20, 34);
  put32(image + at + 24, 2048);
  CHECK(xe_gdfx_find_partition(image, sizeof(image), &partition));
  CHECK(partition.game_offset == 0xFB20 && partition.root_sector == 34 &&
        partition.root_size == 2048);
  /* A root too small or too large to be one, and a descriptor cut off. */
  put32(image + at + 24, 12);
  CHECK(!xe_gdfx_find_partition(image, sizeof(image), &partition));
  put32(image + at + 24, XE_GDFX_ROOT_SIZE_MAX + 1);
  CHECK(!xe_gdfx_find_partition(image, sizeof(image), &partition));
  put32(image + at + 24, 2048);
  CHECK(!xe_gdfx_find_partition(image, at + 27, &partition));
  CHECK(!xe_gdfx_find_partition(image, at + 10, &partition));
  CHECK(xe_gdfx_find_partition(image, at + 28, &partition));

  /* Data is inside the image or it is nowhere. */
  CHECK(xe_gdfx_data(image, sizeof(image), &partition, 34, 2048) ==
        image + 0xFB20 + 34 * XE_GDFX_SECTOR);
  CHECK(xe_gdfx_data(image, sizeof(image), &partition, 39, 2048) != NULL);
  CHECK(!xe_gdfx_data(image, sizeof(image), &partition, 39, 2049));
  CHECK(!xe_gdfx_data(image, sizeof(image), &partition, 40, 1));
  CHECK(!xe_gdfx_data(image, sizeof(image), &partition, 0xFFFFFFFFul, 1));
  CHECK(xe_gdfx_data(image, sizeof(image), &partition, 40, 0) != NULL);
}

static void test_walk(void) {
  static uint8_t table[2 * XE_GDFX_SECTOR];
  char names[256];
  xe_gdfx_walk walk;
  xe_gdfx_entry entry;

  /* m at the root, c and x under it, e to the right of c. */
  memset(table, 0xFF, sizeof(table));
  put_entry(table, 0, 4, 8, 100, 10, 0x80, "m");
  put_entry(table, 4, 0, 12, 101, 11, 0x80, "c");
  put_entry(table, 8, 0, 0, 102, 12, 0x10, "x");
  put_entry(table, 12, 0, 0, 103, 13, 0x80, "e");
  CHECK(walked(table, XE_GDFX_SECTOR, XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == 4);
  CHECK(!strcmp(names, "c,e,m,x,"));
  xe_gdfx_walk_init(&walk, table, XE_GDFX_SECTOR, stack, 2);
  CHECK(xe_gdfx_walk_next(&walk, &entry) && xe_gdfx_walk_next(&walk, &entry));
  CHECK(entry.sector == 103 && entry.length == 13 &&
        entry.attributes == 0x80 && entry.name_length == 1 &&
        entry.name == (const char *)table + 12 * 4 + 14);
  /* The left spine is two deep: a stack of two will do, one will not. */
  CHECK(walked(table, XE_GDFX_SECTOR, 2, names, sizeof(names)) == 4);
  CHECK(walked(table, XE_GDFX_SECTOR, 1, names, sizeof(names)) == -1);

  /* A link into the padding at a sector's end is the entry that starts
   * the next sector. */
  put_entry(table, 8, 0, 500, 102, 12, 0x10, "x");
  put_entry(table, 512, 0, 0, 104, 14, 0x80, "z");
  CHECK(walked(table, sizeof(table), XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == 5);
  CHECK(!strcmp(names, "c,e,m,x,z,"));
  /* With the table ending there, the padding is the end. */
  CHECK(walked(table, XE_GDFX_SECTOR, XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == 4);

  /* An empty directory is one sector of padding. */
  memset(table, 0xFF, sizeof(table));
  CHECK(walked(table, XE_GDFX_SECTOR, XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == 0);
  CHECK(walked(table, 2, XE_GDFX_WALK_STACK_MAX, names, sizeof(names)) == 0);

  /* Damage: no table, a link past the end, an entry or a name cut off by
   * the end. */
  CHECK(walked(table, 0, XE_GDFX_WALK_STACK_MAX, names, sizeof(names)) == -1);
  CHECK(walked(table, 1, XE_GDFX_WALK_STACK_MAX, names, sizeof(names)) == -1);
  put_entry(table, 0, 0, 600, 100, 10, 0x80, "m");
  CHECK(walked(table, XE_GDFX_SECTOR, XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == -1);
  put_entry(table, 0, 0, 0, 100, 10, 0x80, "m");
  CHECK(walked(table, 15, XE_GDFX_WALK_STACK_MAX, names, sizeof(names)) == 1);
  CHECK(walked(table, 14, XE_GDFX_WALK_STACK_MAX, names, sizeof(names)) == -1);
  CHECK(walked(table, 13, XE_GDFX_WALK_STACK_MAX, names, sizeof(names)) == -1);
  put_entry(table, 0, 0, 4, 100, 10, 0x80, "m");
  put_entry(table, 4, 0, 0, 100, 10, 0x80, "name");
  CHECK(walked(table, 16 + 18, XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == 2);
  CHECK(walked(table, 16 + 17, XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == -1);

  /* Links that loop, to the left, to the right and through two entries,
   * end the walk; none runs for ever or past its stack. */
  put_entry(table, 0, 4, 0, 100, 10, 0x80, "m");
  put_entry(table, 4, 4, 0, 100, 10, 0x80, "c");
  CHECK(walked(table, XE_GDFX_SECTOR, XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == -1);
  put_entry(table, 4, 0, 4, 100, 10, 0x80, "c");
  xe_gdfx_walk_init(&walk, table, XE_GDFX_SECTOR, stack,
                    XE_GDFX_WALK_STACK_MAX);
  {
    unsigned long count = 0;
    while (xe_gdfx_walk_next(&walk, &entry)) ++count;
    CHECK(walk.damaged && count <= XE_GDFX_SECTOR / 16 + 1);
  }
  put_entry(table, 0, 4, 0, 100, 10, 0x80, "m");
  put_entry(table, 4, 8, 0, 100, 10, 0x80, "c");
  put_entry(table, 8, 0, 4, 100, 10, 0x80, "x");
  CHECK(walked(table, XE_GDFX_SECTOR, XE_GDFX_WALK_STACK_MAX, names,
               sizeof(names)) == -1);
}

/* Random trees, laid out the way discs are, against the order their
 * names sort in. */
#define NODES 600
static uint8_t big[64 * XE_GDFX_SECTOR];
static struct node { char name[44]; unsigned ordinal, left, right; }
    nodes[NODES];

static int by_name(const void *a, const void *b) {
  return strcmp(((const struct node *)a)->name,
                ((const struct node *)b)->name);
}

static void test_random(void) {
  static char got[NODES * 46], want[NODES * 46];
  unsigned round;
  for (round = 0; round < 300; ++round) {
    unsigned count = 1 + next(round < 8 ? NODES : 60), i, j;
    size_t offset = 0, at = 0;
    memset(big, 0xFF, sizeof(big));
    for (i = 0; i < count; ++i) {
      unsigned length = 1 + next(36);
      size_t entry_size;
      /* Distinct names: the number is part of them. */
      for (j = 0; j < length; ++j) nodes[i].name[j] = (char)('a' + next(26));
      sprintf(nodes[i].name + length, "%05u", i);
      entry_size = (14 + strlen(nodes[i].name) + 3) & ~(size_t)3;
      /* An entry does not span sectors. */
      if (offset % XE_GDFX_SECTOR + entry_size > XE_GDFX_SECTOR)
        offset = (offset / XE_GDFX_SECTOR + 1) * XE_GDFX_SECTOR;
      nodes[i].ordinal = (unsigned)(offset / 4);
      nodes[i].left = nodes[i].right = 0;
      offset += entry_size;
      /* Hang it in the tree by its name, from the first entry down. */
      for (j = 0; i;) {
        unsigned *link = strcmp(nodes[i].name, nodes[j].name) < 0
            ? &nodes[j].left : &nodes[j].right;
        if (!*link) { *link = i; break; }
        j = *link;
      }
    }
    for (i = 0; i < count; ++i)
      put_entry(big, nodes[i].ordinal,
                nodes[i].left ? nodes[nodes[i].left].ordinal : 0,
                nodes[i].right ? nodes[nodes[i].right].ordinal : 0, i, i, 0x80,
                nodes[i].name);
    offset = (offset + XE_GDFX_SECTOR - 1) / XE_GDFX_SECTOR * XE_GDFX_SECTOR;
    if (walked(big, offset, XE_GDFX_WALK_STACK_MAX, got, sizeof(got)) !=
        (int)count) {
      printf("FAIL: random tree %u of %u entries\n", round, count);
      ++failures;
      return;
    }
    qsort(nodes, count, sizeof(nodes[0]), by_name);
    for (i = 0; i < count; ++i) {
      size_t n = strlen(nodes[i].name);
      memcpy(want + at, nodes[i].name, n);
      at += n;
      want[at++] = ',';
    }
    want[at] = 0;
    if (strcmp(got, want)) {
      printf("FAIL: random tree %u order\n", round);
      ++failures;
      return;
    }
  }
}

static void test_find(void) {
  static uint8_t image[40 * XE_GDFX_SECTOR];
  xe_gdfx_partition partition;
  xe_gdfx_entry entry;
  uint8_t *table = image + 34 * XE_GDFX_SECTOR;
  size_t at = 32 * XE_GDFX_SECTOR;
  memcpy(image + at, XE_GDFX_MAGIC, XE_GDFX_MAGIC_SIZE);
  put32(image + at + 20, 34);
  put32(image + at + 24, XE_GDFX_SECTOR);
  CHECK(xe_gdfx_find_partition(image, sizeof(image), &partition));
  CHECK(partition.game_offset == 0);
  memset(table, 0xFF, XE_GDFX_SECTOR);
  put_entry(table, 0, 8, 16, 36, 100, 0x80, "media");
  put_entry(table, 8, 0, 0, 37, 2048, 0x10, "default.xbe");
  put_entry(table, 16, 0, 24, 38, 777, 0x80, "Default.XEX");
  put_entry(table, 24, 0, 0, 0xFFFFFF, 5, 0x80, "far");
  CHECK(xe_gdfx_find_root_file(image, sizeof(image), &partition,
                               "default.xex", &entry));
  CHECK(entry.sector == 38 && entry.length == 777);
  CHECK(xe_gdfx_find_root_file(image, sizeof(image), &partition, "MEDIA",
                               &entry) && entry.sector == 36);
  /* A directory of that name is not the file, and a shorter or longer
   * name is another name. */
  CHECK(!xe_gdfx_find_root_file(image, sizeof(image), &partition,
                                "default.xbe", &entry));
  CHECK(!xe_gdfx_find_root_file(image, sizeof(image), &partition, "medi",
                                &entry));
  CHECK(!xe_gdfx_find_root_file(image, sizeof(image), &partition, "media2",
                                &entry));
  /* Found is found, wherever it says its data is. */
  CHECK(xe_gdfx_find_root_file(image, sizeof(image), &partition, "far",
                               &entry));
  CHECK(!xe_gdfx_data(image, sizeof(image), &partition, entry.sector,
                      entry.length));
  /* A root that is not all in the image holds nothing. */
  CHECK(!xe_gdfx_find_root_file(image, 34 * XE_GDFX_SECTOR + 100, &partition,
                                "media", &entry));
}

int main(void) {
  test_layout();
  test_walk();
  test_random();
  test_find();
  if (failures) return 1;
  printf("PASS: disc partitions, directory walks in tree order, padding, "
         "damaged and looping tables, root lookups\n");
  return 0;
}
