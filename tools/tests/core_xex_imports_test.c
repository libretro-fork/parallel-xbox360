/* libretro/core_xex_imports.h: a module's import table, well formed and
 * with each of its counts and sizes saying more than there is. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_xex_imports.h"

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

static void put16(uint8_t *p, unsigned v) {
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)v;
}

#define NAMES 24
#define FIRST (12 + NAMES)
#define RECORD_A (XE_XEX_IMPORT_LIBRARY_HEADER + 3 * 4)
#define RECORD_B (XE_XEX_IMPORT_LIBRARY_HEADER + 1 * 4)
#define TABLE (FIRST + RECORD_A + RECORD_B)

/* Two names, "xboxkrnl.exe" and "xam.xex", and a record for each: three
 * import slots for the second name, one for the first. Bytes behind the
 * table are 0xEE. */
static uint8_t memory[TABLE + 64];

static void make_table(void) {
  memset(memory, 0xEE, sizeof(memory));
  memset(memory, 0, TABLE);
  put32(memory, TABLE);
  put32(memory + 4, NAMES);
  put32(memory + 8, 2);
  /* 13 bytes with its zero, padded to 16; then 8 bytes. */
  memcpy(memory + 12, "xboxkrnl.exe", 13);
  memcpy(memory + 12 + 16, "xam.xex", 8);
  put32(memory + FIRST, RECORD_A);
  put16(memory + FIRST + 0x24, 1);
  put16(memory + FIRST + 0x26, 3);
  put32(memory + FIRST + 0x28, 0x82000100u);
  put32(memory + FIRST + 0x2C, 0x82000104u);
  put32(memory + FIRST + 0x30, 0x82000108u);
  put32(memory + FIRST + RECORD_A, RECORD_B);
  put16(memory + FIRST + RECORD_A + 0x24, 0);
  put16(memory + FIRST + RECORD_A + 0x26, 1);
  put32(memory + FIRST + RECORD_A + 0x28, 0x82000200u);
}

int main(void) {
  xe_xex_imports imports;
  xe_xex_import_library library;
  uint32_t offset, length = 0;
  const char *name;

  /* As it should be. */
  make_table();
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  CHECK(imports.size == TABLE && imports.names_size == NAMES &&
        imports.name_count == 2);
  name = xe_xex_imports_name(&imports, 0, &length);
  CHECK(name && length == 12 && !strcmp(name, "xboxkrnl.exe"));
  name = xe_xex_imports_name(&imports, 1, &length);
  CHECK(name && length == 7 && !strcmp(name, "xam.xex"));
  CHECK(!xe_xex_imports_name(&imports, 2, &length));
  CHECK(!xe_xex_imports_name(&imports, 0xFFFFFFFFu, &length));
  offset = xe_xex_imports_first(&imports);
  CHECK(offset == FIRST);
  CHECK(xe_xex_imports_next(&imports, &offset, &library));
  CHECK(library.name_index == 1 && library.count == 3 &&
        library.size == RECORD_A && library.data == memory + FIRST);
  CHECK(xe_xex_imports_be32(library.data + XE_XEX_IMPORT_LIBRARY_HEADER + 8) ==
        0x82000108u);
  CHECK(xe_xex_imports_next(&imports, &offset, &library));
  CHECK(library.name_index == 0 && library.count == 1 && offset == TABLE);
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));

  /* More bytes available than the table has changes nothing, fewer and it
   * is no table. */
  CHECK(xe_xex_imports_open(&imports, memory, sizeof(memory)));
  CHECK(imports.size == TABLE);
  CHECK(!xe_xex_imports_open(&imports, memory, TABLE - 1));
  CHECK(!xe_xex_imports_open(&imports, memory, 11));
  CHECK(!xe_xex_imports_open(&imports, NULL, TABLE));
  put32(memory, 8);
  CHECK(!xe_xex_imports_open(&imports, memory, TABLE));

  /* Names that say they are larger than the table. */
  make_table();
  put32(memory + 4, TABLE - 11);
  CHECK(!xe_xex_imports_open(&imports, memory, TABLE));
  put32(memory + 4, 0xFFFFFFFFu);
  CHECK(!xe_xex_imports_open(&imports, memory, TABLE));

  /* More names counted than there are: 33 was one more than the loader's
   * array of name pointers held, and nothing stopped the 33rd. The two that
   * exist are found and no others. */
  make_table();
  put32(memory + 8, 33);
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  CHECK(xe_xex_imports_name(&imports, 1, &length));
  CHECK(!xe_xex_imports_name(&imports, 2, &length));
  CHECK(!xe_xex_imports_name(&imports, 32, &length));
  put32(memory + 8, 0xFFFFFFFFu);
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  CHECK(!xe_xex_imports_name(&imports, 255, &length));

  /* Fewer names counted than the bytes hold: the count is the limit. */
  make_table();
  put32(memory + 8, 1);
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  CHECK(xe_xex_imports_name(&imports, 0, &length));
  CHECK(!xe_xex_imports_name(&imports, 1, &length));

  /* A last name with no zero before the names end. */
  make_table();
  memset(memory + 12 + 16, 'x', 8);
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  CHECK(xe_xex_imports_name(&imports, 0, &length));
  CHECK(!xe_xex_imports_name(&imports, 1, &length));
  /* No names at all, with a count that says otherwise. */
  make_table();
  put32(memory + 4, 0);
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  CHECK(!xe_xex_imports_name(&imports, 0, &length));

  /* A record larger than what is left, smaller than its own header, and of
   * no size, which ends the list. */
  make_table();
  put32(memory + FIRST + RECORD_A, RECORD_B + 4);
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  offset = xe_xex_imports_first(&imports);
  CHECK(xe_xex_imports_next(&imports, &offset, &library));
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));
  put32(memory + FIRST + RECORD_A, XE_XEX_IMPORT_LIBRARY_HEADER - 4);
  offset = FIRST + RECORD_A;
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));
  put32(memory + FIRST + RECORD_A, 0);
  offset = FIRST + RECORD_A;
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));
  put32(memory + FIRST + RECORD_A, 0xFFFFFFFCu);
  offset = FIRST + RECORD_A;
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));

  /* More import slots counted than the record holds. */
  make_table();
  put16(memory + FIRST + 0x26, 4);
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  offset = xe_xex_imports_first(&imports);
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));
  put16(memory + FIRST + 0x26, 0xFFFF);
  offset = xe_xex_imports_first(&imports);
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));

  /* An offset at or past the end, or with less than a record's header
   * left. */
  make_table();
  CHECK(xe_xex_imports_open(&imports, memory, TABLE));
  offset = TABLE;
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));
  offset = TABLE + 400;
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));
  offset = TABLE - 8;
  CHECK(!xe_xex_imports_next(&imports, &offset, &library));

  if (failures) return 1;
  printf("PASS: import tables read within their bytes, with names, records "
         "and slots counted past them refused\n");
  return 0;
}
