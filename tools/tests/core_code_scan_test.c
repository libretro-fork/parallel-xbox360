/* The functions, initialisers and register helpers found in an image. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_code_scan.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

#define BASE 0x82000000u
#define SIZE 0x4000u
#define TEXT (BASE + 0x1000u)
#define BLR 0x4E800020u
#define NOP 0x60000000u

static uint8_t *bytes; /* of just the image's size, for the sanitizer */
static xe_pe_section sections[3];
static xe_code_image image;

static void put(uint32_t address, uint32_t word) {
  uint8_t *p = bytes + (address - BASE);
  p[0] = (uint8_t)(word >> 24);
  p[1] = (uint8_t)(word >> 16);
  p[2] = (uint8_t)(word >> 8);
  p[3] = (uint8_t)word;
}

static uint32_t bl(uint32_t from, uint32_t to) {
  return 0x48000001u | ((to - from) & 0x03FFFFFCu);
}

/* lis and addi of an address, in r3. */
static void put_address(uint32_t at, uint32_t gap, uint32_t value) {
  put(at, 0x3C600000u | (((value + 0x8000u) >> 16) & 0xFFFFu));
  put(at + 4 + gap, 0x38630000u | (value & 0xFFFFu));
}

static void section(int i, const char *name, uint32_t offset, uint32_t size,
    uint32_t flags) {
  memset(&sections[i], 0, sizeof(sections[i]));
  strcpy(sections[i].name, name);
  sections[i].address = BASE + offset;
  sections[i].size = sections[i].raw_size = size;
  sections[i].flags = flags;
}

static void fresh(void) {
  uint32_t i;
  memset(bytes, 0, SIZE);
  section(0, ".rdata", 0x400, 0xC00, 0x40);
  section(1, ".text", 0x1000, 0x2000, 0x20);
  section(2, ".pdata", 0x3000, 0x100, 0x40);
  for (i = TEXT; i < TEXT + 0x2000; i += 4) put(i, NOP);
  image.data = bytes;
  image.base = BASE;
  image.size = SIZE;
  image.low = TEXT;
  image.high = TEXT + 0x2000;
  image.sections = sections;
  image.section_count = 3;
}

/* Whether just these were found, in order and ending with 0. */
static int found(const xe_code_set *set, const uint32_t *expected) {
  uint32_t cursor = 0, address, count = 0;
  while (xe_code_set_next(set, &cursor, &address)) {
    if (address != expected[count]) {
      printf("%08x for %08x\n", (unsigned)address, (unsigned)expected[count]);
      return 0;
    }
    ++count;
  }
  return !expected[count] && count == set->count;
}

static int functions(const uint32_t *expected) {
  xe_code_set set;
  int same;
  if (!xe_code_set_init(&set, image.low, image.high)) return 0;
  xe_code_find_functions(&image, &set);
  same = found(&set, expected);
  xe_code_set_free(&set);
  return same;
}

static int initializers(uint32_t entry, const uint32_t *expected) {
  xe_code_set set;
  int same;
  if (!xe_code_set_init(&set, image.low, image.high)) return 0;
  same = xe_code_find_initializers(&image, entry, &set) &&
      found(&set, expected);
  xe_code_set_free(&set);
  return same;
}

static void test_set(void) {
  static const uint32_t expected[] = {0x1000, 0x107C, 0x1080, 0x10FC, 0};
  xe_code_set set;
  CHECK(!xe_code_set_init(&set, 0x1000, 0x1000));
  xe_code_set_add(&set, 0x1000);
  CHECK(!set.count && !xe_code_set_init(&set, 0xFFFFFFFFu, 0));
  CHECK(!xe_code_set_init(&set, 0x1002, 0x2000));
  CHECK(xe_code_set_init(&set, 0x1000, 0x1100));
  xe_code_set_add(&set, 0x10FC);
  xe_code_set_add(&set, 0x1080);
  xe_code_set_add(&set, 0x107C);
  xe_code_set_add(&set, 0x1000);
  xe_code_set_add(&set, 0x1080);
  xe_code_set_add(&set, 0x1100);
  xe_code_set_add(&set, 0xFFC);
  xe_code_set_add(&set, 0x1002);
  xe_code_set_add(&set, 0);
  CHECK(found(&set, expected));
  xe_code_set_free(&set);
}

static void test_functions(void) {
  uint32_t expected[8];
  memset(expected, 0, sizeof(expected));
  fresh();
  CHECK(functions(expected));

  /* The link register is saved, at a multiple of 8. */
  put(TEXT + 0x20, 0x7D8802A6u);
  put(TEXT + 0x34, 0x7D8802A6u);
  expected[0] = TEXT + 0x20;
  CHECK(functions(expected));
  /* After a return and padding, and not after padding alone. */
  put(TEXT + 0x40, BLR);
  for (expected[7] = 0x44; expected[7] < 0x60; expected[7] += 4)
    put(TEXT + expected[7], 0);
  put(TEXT + 0x84, 0);
  expected[7] = 0;
  expected[1] = TEXT + 0x60;
  CHECK(functions(expected));
  /* Called, forwards and backwards, and not where no function starts. */
  put(TEXT + 0x100, bl(TEXT + 0x100, TEXT + 0x200));
  put(TEXT + 0x104, bl(TEXT + 0x104, TEXT + 0x10));
  put(TEXT + 0x108, bl(TEXT + 0x108, TEXT + 0x204));
  put(TEXT + 0x10C, bl(TEXT + 0x10C, BASE + 0x800));
  put(TEXT + 0x110, bl(TEXT + 0x110, TEXT + 0x300) & ~1u);
  expected[0] = TEXT + 0x10;
  expected[1] = TEXT + 0x20;
  expected[2] = TEXT + 0x60;
  expected[3] = TEXT + 0x200;
  CHECK(functions(expected));

  /* A leaf right after a return, by its address alone. */
  fresh();
  memset(expected, 0, sizeof(expected));
  put(TEXT + 0x400, BLR);
  put_address(TEXT + 0x10, 0, TEXT + 0x404);
  expected[0] = TEXT + 0x404;
  CHECK(functions(expected));
  put_address(TEXT + 0x10, 60, TEXT + 0x404);
  CHECK(functions(expected));
  fresh();
  put(TEXT + 0x400, BLR);
  expected[0] = 0;
  put_address(TEXT + 0x10, 64, TEXT + 0x404); /* too far from it */
  CHECK(functions(expected));
  fresh();
  put(TEXT + 0x400, BLR);
  put_address(TEXT + 0x10, 4, TEXT + 0x404);
  put(TEXT + 0x14, bl(TEXT + 0x14, TEXT + 0x204)); /* a call between */
  CHECK(functions(expected));
  put(TEXT + 0x14, 0x7C632214u); /* or another write of r3 */
  CHECK(functions(expected));
  put(TEXT + 0x14, NOP);
  put(TEXT + 0x404, TEXT + 0x500); /* a switch's table */
  CHECK(functions(expected));

  /* As the compiler lists them, up to the first that is none. */
  fresh();
  put(BASE + 0x3000, TEXT + 0x700);
  put(BASE + 0x3008, TEXT + 0x70C);
  put(BASE + 0x3018, TEXT + 0x800);
  expected[0] = TEXT + 0x700;
  expected[1] = TEXT + 0x70C;
  CHECK(functions(expected));

  /* Code from the image's first byte, with nothing before it. */
  fresh();
  section(1, ".text", 0, SIZE, 0x20);
  image.low = BASE;
  image.high = BASE + SIZE;
  put(BASE, 0x7D8802A6u);
  memset(expected, 0, sizeof(expected));
  expected[0] = BASE;
  CHECK(functions(expected));
}

static void test_initializers(void) {
  uint32_t expected[4];
  memset(expected, 0, sizeof(expected));
  fresh();
  /* The entry point calls one that has the bounds. */
  put(TEXT, bl(TEXT, TEXT + 0x100));
  put(TEXT + 4, BLR);
  put_address(TEXT + 0x100, 0, BASE + 0x500);
  put_address(TEXT + 0x108, 0, BASE + 0x514);
  put(TEXT + 0x110, BLR);
  put(BASE + 0x504, TEXT + 0x300);
  put(BASE + 0x508, 0xFFFFFFFFu);
  put(BASE + 0x50C, TEXT + 0x200);
  expected[0] = TEXT + 0x200;
  expected[1] = TEXT + 0x300;
  CHECK(initializers(TEXT, expected));
  /* Something else in it. */
  put(BASE + 0x508, 0x1234);
  expected[0] = 0;
  CHECK(initializers(TEXT, expected));
  put(BASE + 0x508, 0);
  /* No code to start from. */
  CHECK(initializers(BASE + 0x500, expected) && initializers(0, expected));
  /* Three calls down is too far. */
  put(TEXT, bl(TEXT, TEXT + 0x800));
  put(TEXT + 0x800, bl(TEXT + 0x800, TEXT + 0x900));
  put(TEXT + 0x804, BLR);
  put(TEXT + 0x900, bl(TEXT + 0x900, TEXT + 0x100));
  put(TEXT + 0x904, BLR);
  CHECK(initializers(TEXT, expected));
  put(TEXT + 0x800, bl(TEXT + 0x800, TEXT + 0x100));
  expected[0] = TEXT + 0x200;
  CHECK(initializers(TEXT, expected));
}

static void test_helpers(void) {
  /* Of the instructions that were listed one by one before. */
  static const uint32_t hashes[] = {0x9EE9DA3Du, 0x488A5D85u, 0xB12D88D1u};
  int kind;
  for (kind = 0; kind < XE_CODE_HELPERS_KINDS; ++kind) {
    const uint32_t words = xe_code_helpers_words(kind);
    uint32_t hash = 0x811C9DC5u, i, at, starts[3];
    xe_code_helper helper;
    fresh();
    for (i = 0; i < words; ++i) {
      const uint32_t word = xe_code_helpers_word(kind, i);
      int shift;
      for (shift = 24; shift >= 0; shift -= 8)
        hash = (hash ^ ((word >> shift) & 0xFF)) * 0x01000193u;
    }
    if (hash != hashes[kind]) printf("%d: 0x%08X\n", kind, (unsigned)hash);
    CHECK(hash == hashes[kind]);

    for (i = 0; xe_code_helpers_at(kind, i, &helper); ++i) {
      const uint32_t code = xe_code_helpers_word(kind,
          helper.offset / 4 + (kind == XE_CODE_HELPERS_VMX));
      uint32_t reg = (code >> 21) & 31;
      if ((code >> 26) == 4) reg |= ((code >> 2) & 3) << 5;
      CHECK(reg == helper.index && helper.index >= 14);
      CHECK(helper.end_offset ? xe_code_helpers_word(kind,
          helper.end_offset / 4) == BLR : kind == XE_CODE_HELPERS_VMX);
      CHECK(helper.restore == (i >= (kind == XE_CODE_HELPERS_VMX ? 82u : 18u)));
    }
    CHECK(i == (kind == XE_CODE_HELPERS_VMX ? 164u : 36u));

    /* Up to the image's last word, and a word more than there is. */
    at = BASE + SIZE - words * 4;
    for (i = 0; i < words; ++i) put(at + i * 4, xe_code_helpers_word(kind, i));
    memset(starts, 0, sizeof(starts));
    xe_code_find_helpers(&image, BASE, 0xFFFFFFFFu, starts);
    CHECK(starts[kind] == at && !starts[(kind + 1) % 3] &&
        !starts[(kind + 2) % 3]);
    memset(starts, 0, sizeof(starts));
    xe_code_find_helpers(&image, BASE, at, starts);
    CHECK(!starts[kind]);
    memmove(bytes, bytes + 4, SIZE - 4);
    put(BASE + SIZE - 4, xe_code_helpers_word(kind, 0));
    put(at - 4 + words * 2, 0);
    xe_code_find_helpers(&image, BASE, BASE + SIZE, starts);
    CHECK(!starts[kind]);
  }
}

/* Code and headers that say anything. */
static void test_noise(void) {
  static const uint32_t words[] = {0, 0, 0xFFFFFFFFu, BLR, 0x7D8802A6u, NOP,
      0xF9C1FF68u, 0xD9CCFF70u, 0x3960FEE0u, 0x48000001u, 0x4BFFFFFDu,
      0x3C608200u, 0x38630500u, 0x60631000u, TEXT, TEXT + 8};
  uint32_t state = 1, round, i;
#define NEXT() (state = state * 1664525u + 1013904223u, state >> 8)
  for (round = 0; round < 3000; ++round) {
    uint32_t starts[3] = {0, 0, 0};
    xe_code_set set;
    fresh();
    for (i = 0; i < SIZE; i += 4) {
      const uint32_t r = NEXT();
      put(BASE + i, (r & 0x30) ? words[r & 15] : r * 257u);
    }
    for (i = 0; i < 3; ++i) {
      if (NEXT() & 1) sections[i].address = BASE + NEXT() % (SIZE * 2);
      if (NEXT() & 1) sections[i].size = NEXT() % (SIZE * 2);
      if (!(NEXT() & 7)) sections[i].address = NEXT() << 8;
      if (!(NEXT() & 7)) sections[i].size = NEXT() << 8;
      if (NEXT() & 1) sections[i].raw_size = NEXT();
      if (!(NEXT() & 3)) sections[i].flags ^= 0x20;
    }
    image.size = NEXT() & 1 ? SIZE : NEXT() % SIZE;
    if (NEXT() & 1) image.low = BASE + (NEXT() % SIZE & ~3u);
    if (NEXT() & 1) image.high = BASE + (NEXT() % (SIZE * 2) & ~3u);
    if (xe_code_set_init(&set, image.low, image.high)) {
      uint32_t cursor = 0, address, count = 0, last = 0;
      xe_code_find_functions(&image, &set);
      xe_code_find_initializers(&image, image.low, &set);
      while (xe_code_set_next(&set, &cursor, &address)) {
        CHECK(address > last && xe_code_is_code(&image, address));
        last = address;
        ++count;
      }
      CHECK(count == set.count);
      xe_code_set_free(&set);
    }
    xe_code_find_helpers(&image, image.low, image.high, starts);
  }
}

int main(void) {
  bytes = (uint8_t *)malloc(SIZE);
  if (!bytes) return 1;
  test_set();
  test_functions();
  test_initializers();
  test_helpers();
  test_noise();
  free(bytes);
  if (failures) return 1;
  printf("core_code_scan_test: ok\n");
  return 0;
}
