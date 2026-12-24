/* What a module exports, from images with offsets and counts that lie. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core_xex_exports.h"

#define CHECK(x) do { if (!(x)) { \
  fprintf(stderr, "FAIL %u: %s\n", (unsigned)__LINE__, #x); abort(); } } while (0)

#define SIZE 0x200u

static void le32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void be32(uint8_t *p, uint32_t v) {
  p[3] = (uint8_t)v; p[2] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)(v >> 16); p[0] = (uint8_t)(v >> 24);
}

/* A directory at 0x20 with three functions and the names "one" and "two". */
static void make(uint8_t *image) {
  uint8_t *d = image + 0x20;
  memset(image, 0xEE, SIZE);
  le32(d + 20, 3); le32(d + 24, 2);
  le32(d + 28, 0x40); le32(d + 32, 0x50); le32(d + 36, 0x60);
  le32(d + 0x40, 0x100); le32(d + 0x44, 0x104); le32(d + 0x48, 0x108);
  le32(d + 0x50, 0x70); le32(d + 0x54, 0x74);
  d[0x60] = 2; d[0x61] = 0; d[0x62] = 0; d[0x63] = 0;
  memcpy(d + 0x70, "one", 4); memcpy(d + 0x74, "two", 4);
}

/* Every name and function there is, read. */
static unsigned walk(const uint8_t *image, uint32_t size, uint32_t start) {
  xe_xex_names view;
  uint32_t i, length, function, offset;
  unsigned found = 0;
  if (!xe_xex_names_open(&view, image, size, start)) return 0;
  for (i = 0; i < view.name_count; ++i) {
    const char *name = xe_xex_names_name(&view, i, &length, &function);
    if (!name) continue;
    CHECK(strlen(name) == length);
    if (xe_xex_names_function(&view, function, &offset)) ++found;
  }
  CHECK(!xe_xex_names_function(&view, view.function_count, &offset));
  CHECK(!xe_xex_names_name(&view, view.name_count, &length, &function));
  return found;
}

static void test_names(void) {
  static const uint32_t bad[] = {0, 1, 0x1DF, 0x1E0, 0x1E1, 0x7FFFFFFFu,
                                 0xFFFFFFE0u, 0xFFFFFFFFu};
  uint8_t *image = (uint8_t *)malloc(SIZE);
  uint8_t *cut;
  xe_xex_names view;
  uint32_t length, function, offset, i, j, seed = 1;
  CHECK(image);
  make(image);
  CHECK(xe_xex_names_open(&view, image, SIZE, 0x20));
  CHECK(view.function_count == 3 && view.name_count == 2);
  CHECK(!strcmp(xe_xex_names_name(&view, 0, &length, &function), "one"));
  CHECK(length == 3 && function == 2);
  CHECK(xe_xex_names_function(&view, function, &offset) && offset == 0x108);
  CHECK(!strcmp(xe_xex_names_name(&view, 1, &length, &function), "two"));
  CHECK(function == 0 && walk(image, SIZE, 0x20) == 2);
  CHECK(!xe_xex_names_open(&view, image, SIZE, SIZE - 39));
  CHECK(!xe_xex_names_open(&view, image, SIZE, SIZE + 1));
  CHECK(!xe_xex_names_open(&view, image, SIZE, 0xFFFFFFFFu));
  CHECK(!xe_xex_names_open(&view, NULL, SIZE, 0));

  /* Each field and entry with each number that is out of the image. */
  for (i = 20; i < 0x58; i += 4)
    for (j = 0; j < sizeof(bad) / sizeof(*bad); ++j) {
      make(image);
      le32(image + 0x20 + i, bad[j]);
      walk(image, SIZE, 0x20);
    }
  /* A name that runs to the end of the image and past it. */
  make(image);
  le32(image + 0x20 + 0x50, SIZE - 0x20 - 4);
  CHECK(walk(image, SIZE, 0x20) == 1);

  /* The image cut at every length, in memory of just that size. */
  make(image);
  for (i = 0; i <= SIZE; ++i) {
    cut = (uint8_t *)malloc(i ? i : 1);
    CHECK(cut);
    memcpy(cut, image, i);
    walk(cut, i, 0x20);
    free(cut);
  }
  /* Noise. */
  for (i = 0; i < 20000; ++i) {
    make(image);
    for (j = 0; j < 4; ++j) {
      seed = seed * 1664525u + 1013904223u;
      image[0x20 + (seed >> 8) % 0x78] = (uint8_t)(seed >> 24);
    }
    walk(image, SIZE, 0x20);
  }
  free(image);
}

static void test_ordinals(void) {
  uint8_t image[0x40];
  uint32_t address = 0;
  memset(image, 0, sizeof(image));
  be32(image + 0x20, 0x8800);
  be32(image + 0x24, 3);
  be32(image + 0x28, 5);
  be32(image + 0x2C, 0x100);
  be32(image + 0x34, 0x12345);
  CHECK(xe_xex_export_address(image, sizeof(image), 0, 5, &address));
  CHECK(address == 0x88000100u);
  CHECK(xe_xex_export_address(image, sizeof(image), 0, 7, &address));
  CHECK(address == 0x88012345u);
  CHECK(!xe_xex_export_address(image, sizeof(image), 0, 4, &address));
  CHECK(!xe_xex_export_address(image, sizeof(image), 0, 8, &address));
  /* More entries than there is room for. */
  be32(image + 0x24, 0xFFFFFFFFu);
  CHECK(xe_xex_export_address(image, sizeof(image), 0, 9, &address));
  CHECK(!xe_xex_export_address(image, sizeof(image), 0, 10, &address));
  CHECK(!xe_xex_export_address(image, sizeof(image), 0x15, 5, &address));
  CHECK(!xe_xex_export_address(image, sizeof(image), 0x41, 5, &address));
  CHECK(!xe_xex_export_address(image, sizeof(image), 0xFFFFFFF0u, 5, &address));
}

static void test_text(void) {
  uint8_t header[12];
  uint32_t length = 9;
  memcpy(header + 4, "ab\0defgh", 8);
  be32(header, 12);
  CHECK(!strcmp(xe_xex_header_text(header, &length), "ab") && length == 2);
  header[6] = 'c';
  CHECK(!memcmp(xe_xex_header_text(header, &length), "abcdefgh", 8));
  CHECK(length == 8);
  be32(header, 4);
  xe_xex_header_text(header, &length);
  CHECK(!length);
  be32(header, 0);
  length = 9;
  CHECK(xe_xex_header_text(header, &length) && !length);
  CHECK(xe_xex_header_text(NULL, &length) && !length);
}

int main(void) {
  test_names();
  test_ordinals();
  test_text();
  puts("PASS: exports by name and ordinal, and header texts, in their bytes");
  return 0;
}
