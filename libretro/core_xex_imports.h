#ifndef XENIA_LIBRETRO_CORE_XEX_IMPORTS_H_
#define XENIA_LIBRETRO_CORE_XEX_IMPORTS_H_

#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

/* A module's import table, as its header carries it: a table of library
 * names, then for each library a record with its version and the addresses
 * of its import slots. Every count, size and index in it comes from the
 * file, so each is checked against the bytes there are before it is used.
 *
 *   0  size of the whole table
 *   4  bytes of names
 *   8  number of names
 *  12  the names, each ending in a zero and padded to four bytes
 *      the library records, each:
 *        0  size of the record
 *     0x24  index of the library's name
 *     0x26  number of import slots
 *     0x28  their addresses, four bytes each
 * All big-endian. */

#define XE_XEX_IMPORT_LIBRARY_HEADER 0x28

typedef struct xe_xex_imports {
  const uint8_t *data;
  /* The table's size, no more than the bytes available for it. */
  uint32_t size;
  uint32_t names_size;
  uint32_t name_count;
} xe_xex_imports;

typedef struct xe_xex_import_library {
  /* The record, whose import slot addresses start at
   * XE_XEX_IMPORT_LIBRARY_HEADER. */
  const uint8_t *data;
  uint32_t size;
  uint32_t name_index;
  /* As many as the record has room for. */
  uint32_t count;
} xe_xex_import_library;

static INLINE uint32_t xe_xex_imports_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Takes the table at @data, of which @available bytes can be read. Returns
 * 0 when the table says it is larger than that, or its names are. */
static INLINE int xe_xex_imports_open(xe_xex_imports *imports,
    const void *data, size_t available) {
  const uint8_t *bytes = (const uint8_t *)data;
  uint32_t size, names_size;
  if (!bytes || available < 12) return 0;
  size = xe_xex_imports_be32(bytes);
  names_size = xe_xex_imports_be32(bytes + 4);
  if (size < 12 || size > available || names_size > size - 12) return 0;
  imports->data = bytes;
  imports->size = size;
  imports->names_size = names_size;
  imports->name_count = xe_xex_imports_be32(bytes + 8);
  return 1;
}

/* The name with this index and its length, or NULL when the table has no
 * such name or the name does not end inside the table. */
static INLINE const char *xe_xex_imports_name(const xe_xex_imports *imports,
    uint32_t index, uint32_t *out_length) {
  const uint8_t *names = imports->data + 12;
  uint32_t offset = 0, current = 0;
  if (index >= imports->name_count) return NULL;
  while (offset < imports->names_size) {
    uint32_t length = 0;
    while (offset + length < imports->names_size && names[offset + length])
      ++length;
    if (offset + length >= imports->names_size) return NULL;
    if (current == index) {
      if (out_length) *out_length = length;
      return (const char *)(names + offset);
    }
    ++current;
    /* Past the zero, to the next multiple of four. */
    offset += length + 1;
    offset = (offset + 3u) & ~3u;
  }
  return NULL;
}

/* Where the first library record is. */
static INLINE uint32_t xe_xex_imports_first(const xe_xex_imports *imports) {
  return imports->names_size + 12;
}

/* Reads the library record at *@offset and moves *@offset past it. Returns
 * 0 at the end of the table, at a record of no size, and at one that does
 * not fit in what is left or cannot hold the slots it counts. */
static INLINE int xe_xex_imports_next(const xe_xex_imports *imports,
    uint32_t *offset, xe_xex_import_library *library) {
  const uint8_t *record;
  uint32_t left, size, count;
  if (*offset >= imports->size) return 0;
  left = imports->size - *offset;
  if (left < XE_XEX_IMPORT_LIBRARY_HEADER) return 0;
  record = imports->data + *offset;
  size = xe_xex_imports_be32(record);
  if (size < XE_XEX_IMPORT_LIBRARY_HEADER || size > left) return 0;
  count = ((uint32_t)record[0x26] << 8) | record[0x27];
  if (count > (size - XE_XEX_IMPORT_LIBRARY_HEADER) / 4) return 0;
  library->data = record;
  library->size = size;
  library->name_index = ((uint32_t)record[0x24] << 8) | record[0x25];
  library->count = count;
  *offset += size;
  return 1;
}

#endif /* XENIA_LIBRETRO_CORE_XEX_IMPORTS_H_ */
