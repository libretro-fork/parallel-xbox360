/* libretro/core_xdbf.h: an XDBF file's tables against its size, entries
 * against its data, a file's size from its parts, and a cursor that stops at
 * the end of an entry. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_xdbf.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static void header(uint8_t *file, uint32_t entry_count, uint32_t entry_used,
                   uint32_t free_count, uint32_t free_used) {
  put32(file, XE_XDBF_MAGIC);
  put32(file + 4, 0x10000);
  put32(file + 8, entry_count);
  put32(file + 12, entry_used);
  put32(file + 16, free_count);
  put32(file + 20, free_used);
}

static void layouts(void) {
  uint8_t file[24 + 3 * 18 + 2 * 8 + 10];
  struct xe_xdbf_layout l;
  size_t size;

  memset(file, 0, sizeof(file));
  header(file, 3, 2, 2, 1);
  CHECK(xe_xdbf_layout_read(file, sizeof(file), &l));
  CHECK(l.entry_count == 3 && l.entry_used == 2 && l.free_count == 2 &&
        l.free_used == 1);
  CHECK(l.free_offset == 24 + 3 * 18);
  CHECK(l.data_offset == 24 + 3 * 18 + 2 * 8 && l.data_bytes == 10);

  /* Every shorter file: the tables are all inside from 94 bytes on. */
  for (size = 0; size < sizeof(file); ++size) {
    int ok = xe_xdbf_layout_read(file, size, &l);
    CHECK(ok == (size >= 24 + 3 * 18 + 2 * 8));
    if (ok) {
      CHECK(l.data_bytes == size - 94);
    }
  }
  CHECK(!xe_xdbf_layout_read(NULL, sizeof(file), &l));

  /* Another file's magic. */
  file[3] = 'G';
  CHECK(!xe_xdbf_layout_read(file, sizeof(file), &l));
  file[3] = 'F';

  /* More used than there are rows: as many as there are. */
  header(file, 3, 4, 2, 1);
  CHECK(xe_xdbf_layout_read(file, sizeof(file), &l) && l.entry_used == 3 &&
        l.free_used == 1);
  header(file, 3, 0xFFFFFFFFu, 2, 0xFFFFFFFFu);
  CHECK(xe_xdbf_layout_read(file, sizeof(file), &l) && l.entry_used == 3 &&
        l.free_used == 2);
  header(file, 3, 3, 2, 2);
  CHECK(xe_xdbf_layout_read(file, sizeof(file), &l) && l.entry_used == 3 &&
        l.free_used == 2);

  /* Counts whose tables wrap 32 bits when multiplied. */
  header(file, 0x0E38E38F, 0, 0, 0); /* * 18 = 0x1_0000000E */
  CHECK(!xe_xdbf_layout_read(file, sizeof(file), &l));
  header(file, 0, 0, 0x20000001, 0); /* * 8 = 0x1_00000008 */
  CHECK(!xe_xdbf_layout_read(file, sizeof(file), &l));
  header(file, 0xFFFFFFFFu, 0, 0xFFFFFFFFu, 0);
  CHECK(!xe_xdbf_layout_read(file, sizeof(file), &l));
  /* One row too many of each. */
  header(file, 4, 0, 1, 0);
  CHECK(xe_xdbf_layout_read(file, sizeof(file), &l) && l.data_bytes == 0);
  header(file, 4, 0, 2, 0);
  CHECK(!xe_xdbf_layout_read(file, sizeof(file), &l));
  header(file, 5, 0, 0, 0);
  CHECK(!xe_xdbf_layout_read(file, sizeof(file), &l));

  /* No tables at all. */
  header(file, 0, 0, 0, 0);
  CHECK(xe_xdbf_layout_read(file, 24, &l) && l.data_bytes == 0 &&
        l.data_offset == 24);
}

static void spans(void) {
  uint32_t end;
  uint32_t total;

  CHECK(xe_xdbf_span_ok(10, 0, 10));
  CHECK(xe_xdbf_span_ok(10, 10, 0));
  CHECK(xe_xdbf_span_ok(10, 4, 6));
  CHECK(!xe_xdbf_span_ok(10, 4, 7));
  CHECK(!xe_xdbf_span_ok(10, 11, 0));
  CHECK(!xe_xdbf_span_ok(10, 1, 0xFFFFFFFFu));
  CHECK(!xe_xdbf_span_ok(10, 0xFFFFFFFFu, 2));
  CHECK(!xe_xdbf_span_ok(0, 0, 1));
  CHECK(xe_xdbf_span_ok(0, 0, 0));
  CHECK(xe_xdbf_span_ok(0xFFFFFFFFu, 1, 0xFFFFFFFEu));

  end = 5;
  CHECK(xe_xdbf_extent(&end, 0, 3) && end == 5);
  CHECK(xe_xdbf_extent(&end, 4, 4) && end == 8);
  CHECK(xe_xdbf_extent(&end, 20, 0) && end == 20);
  CHECK(!xe_xdbf_extent(&end, 2, 0xFFFFFFFEu) && end == 20);
  CHECK(!xe_xdbf_extent(&end, 0xFFFFFFFFu, 1) && end == 20);
  CHECK(xe_xdbf_extent(&end, 1, 0xFFFFFFFEu) && end == 0xFFFFFFFFu);

  CHECK(xe_xdbf_table_count(512, 0, 512) == 512);
  CHECK(xe_xdbf_table_count(512, 512, 512) == 512);
  CHECK(xe_xdbf_table_count(512, 513, 512) == 1024);
  CHECK(xe_xdbf_table_count(512, 1024, 512) == 1024);
  CHECK(xe_xdbf_table_count(512, 1025, 512) == 1536);
  CHECK(xe_xdbf_table_count(0, 0, 512) == 0);
  CHECK(xe_xdbf_table_count(0, 1, 512) == 512);
  CHECK(xe_xdbf_table_count(3, 2, 512) == 3);
  CHECK(xe_xdbf_table_count(3, 4, 512) == 512);
  CHECK(xe_xdbf_table_count(3, 7, 0) == 7);
  CHECK(xe_xdbf_table_count(0, 0xFFFFFE00u, 512) == 0xFFFFFE00u);
  CHECK(xe_xdbf_table_count(0, 0xFFFFFE01u, 512) == 0);
  CHECK(xe_xdbf_table_count(0, 0xFFFFFFFFu, 512) == 0);
  CHECK(xe_xdbf_table_count(0, 0xFFFFFFFFu, 1000) == 0);
  CHECK(xe_xdbf_table_count(0, 4294966000u, 1000) == 4294966000u);

  CHECK(xe_xdbf_file_bytes(0, 0, 0, &total) && total == 24);
  CHECK(xe_xdbf_file_bytes(512, 512, 100, &total) &&
        total == 24 + 512 * 18 + 512 * 8 + 100);
  CHECK(xe_xdbf_file_bytes(1, 1, 0xFFFFFFFFu - 50, &total) &&
        total == 0xFFFFFFFFu);
  total = 7;
  CHECK(!xe_xdbf_file_bytes(1, 1, 0xFFFFFFFFu - 49, &total) && total == 7);
  CHECK(!xe_xdbf_file_bytes(0x0E38E38F, 0, 0, &total));
  CHECK(!xe_xdbf_file_bytes(0, 0x20000000, 0, &total));
  CHECK(!xe_xdbf_file_bytes(0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, &total));
}

static void cursors(void) {
  /* An XPBM section of 24 bytes, then two more. */
  uint8_t entry[26];
  struct xe_xdbf_cursor c;
  uint32_t value, size;
  const uint8_t *p;
  size_t i;

  for (i = 0; i < sizeof(entry); ++i) {
    entry[i] = (uint8_t)(i + 1);
  }
  put32(entry, 0x5850424D);
  put32(entry + 8, 20);

  xe_xdbf_cursor_set(&c, entry, sizeof(entry));
  CHECK(xe_xdbf_left(&c) == 26);
  CHECK(!xe_xdbf_take_section(&c, 0x58414348, &size) && c.at == 0);
  CHECK(xe_xdbf_take_section(&c, 0x5850424D, &size) && size == 20 &&
        c.at == 12);
  CHECK(xe_xdbf_take_u32(&c, &value) && value == 0x0D0E0F10u);
  CHECK(xe_xdbf_take_u16(&c, &value) && value == 0x1112u && c.at == 18);

  /* Records: as many as are left, never more. */
  CHECK(xe_xdbf_fit(&c, 100, 4) == 2);
  CHECK(xe_xdbf_fit(&c, 1, 4) == 1);
  CHECK(xe_xdbf_fit(&c, 0xFFFFFFFFu, 1) == 8);
  CHECK(xe_xdbf_fit(&c, 5, 0) == 0);
  CHECK(!xe_xdbf_take_array(&c, 3, 4) && c.at == 18);
  CHECK(!xe_xdbf_take_array(&c, (size_t)-1, 4) && c.at == 18);
  CHECK(!xe_xdbf_take_array(&c, ((size_t)-1) / 4 + 2, 4) && c.at == 18);
  CHECK(!xe_xdbf_take_array(&c, 1, 0) && c.at == 18);
  p = xe_xdbf_take_array(&c, 0, 4);
  CHECK(p == entry + 18 && c.at == 18);
  p = xe_xdbf_take_array(&c, 2, 4);
  CHECK(p == entry + 18 && c.at == 26);

  /* At the end: nothing more, and the cursor stays. */
  CHECK(xe_xdbf_left(&c) == 0);
  CHECK(!xe_xdbf_take(&c, 1) && c.at == 26);
  CHECK(xe_xdbf_take(&c, 0) == entry + 26);
  CHECK(!xe_xdbf_take_u16(&c, &value) && !xe_xdbf_take_u32(&c, &value));
  CHECK(!xe_xdbf_take_section(&c, 0x5850424D, &size));
  CHECK(!xe_xdbf_take(&c, (size_t)-1) && c.at == 26);

  /* The section's end: its size and the magic past its start. */
  c.at = 20;
  CHECK(xe_xdbf_section_end(&c, 0, 20) && c.at == 24);
  c.at = 20;
  CHECK(xe_xdbf_section_end(&c, 0, 22) && c.at == 26);
  c.at = 20;
  CHECK(!xe_xdbf_section_end(&c, 0, 23) && c.at == 20);
  CHECK(!xe_xdbf_section_end(&c, 0, 0xFFFFFFFFu) && c.at == 20);
  CHECK(!xe_xdbf_section_end(&c, 0, 0xFFFFFFFCu) && c.at == 20);
  CHECK(!xe_xdbf_section_end(&c, 27, 0) && c.at == 20);
  CHECK(!xe_xdbf_section_end(&c, (size_t)-1, 4) && c.at == 20);
  /* Never back over what was read. */
  CHECK(!xe_xdbf_section_end(&c, 0, 15) && c.at == 20);
  CHECK(xe_xdbf_section_end(&c, 0, 16) && c.at == 20);

  /* A short entry has no section header, and none at all has nothing. */
  xe_xdbf_cursor_set(&c, entry, 11);
  CHECK(!xe_xdbf_take_section(&c, 0x5850424D, &size) && c.at == 0);
  xe_xdbf_cursor_set(&c, NULL, 40);
  CHECK(xe_xdbf_left(&c) == 0 && !xe_xdbf_take(&c, 1));
  CHECK(!xe_xdbf_take_section(&c, 0x5850424D, NULL));
}

int main(void) {
  layouts();
  spans();
  cursors();
  if (failures) {
    printf("core_xdbf_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_xdbf_test: ok\n");
  return 0;
}
