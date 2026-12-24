#ifndef XENIA_LIBRETRO_CORE_XEX_EXPORTS_H_
#define XENIA_LIBRETRO_CORE_XEX_EXPORTS_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_inline.h>

/* What a loaded module exports, read from its image. Every offset and count
 * is the file's, and nothing outside the @size bytes of the image is read. */

/* The PE export directory, for exports with names. Little-endian, and unlike
 * a PE's its offsets count from the directory itself. */
typedef struct xe_xex_names {
  const uint8_t *image;
  uint32_t size;
  uint32_t start;
  /* Offsets in the image, and no more entries than fit after them. */
  uint32_t functions, function_count;
  uint32_t names, ordinals, name_count;
} xe_xex_names;

static INLINE uint32_t xe_xex_exports_le32(const uint8_t *p) {
  return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[1] << 8) | (uint32_t)p[0];
}

static INLINE uint32_t xe_xex_exports_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* The offset in the image of a table @offset past the directory, with *@count
 * cut to the entries of @bytes there is room for: none outside the image. */
static INLINE uint32_t xe_xex_names_table(const xe_xex_names *view,
    uint32_t offset, uint32_t bytes, uint32_t *count) {
  uint32_t room;
  if (offset > view->size - view->start) {
    *count = 0;
    return 0;
  }
  offset += view->start;
  room = (view->size - offset) / bytes;
  if (*count > room) *count = room;
  return offset;
}

/* Returns 0 for a directory that is not in the image. */
static INLINE int xe_xex_names_open(xe_xex_names *view, const uint8_t *image,
    uint32_t size, uint32_t start) {
  const uint8_t *directory;
  uint32_t ordinal_count;
  if (!image || start > size || size - start < 40) return 0;
  directory = image + start;
  view->image = image;
  view->size = size;
  view->start = start;
  view->function_count = xe_xex_exports_le32(directory + 20);
  view->name_count = xe_xex_exports_le32(directory + 24);
  ordinal_count = view->name_count;
  view->functions = xe_xex_names_table(view,
      xe_xex_exports_le32(directory + 28), 4, &view->function_count);
  view->names = xe_xex_names_table(view,
      xe_xex_exports_le32(directory + 32), 4, &view->name_count);
  view->ordinals = xe_xex_names_table(view,
      xe_xex_exports_le32(directory + 36), 2, &ordinal_count);
  if (view->name_count > ordinal_count) view->name_count = ordinal_count;
  return 1;
}

/* The offset in the image of function @index. Returns 0 if there is none. */
static INLINE int xe_xex_names_function(const xe_xex_names *view,
    uint32_t index, uint32_t *offset) {
  if (index >= view->function_count) return 0;
  *offset = xe_xex_exports_le32(view->image + view->functions +
      (size_t)index * 4);
  return 1;
}

/* Name @index, *@length long, and the index of its function. NULL when there
 * is none, or it does not end in the image. */
static INLINE const char *xe_xex_names_name(const xe_xex_names *view,
    uint32_t index, uint32_t *length, uint32_t *function) {
  const uint8_t *name, *end, *ordinal;
  uint32_t offset;
  if (index >= view->name_count) return NULL;
  offset = xe_xex_exports_le32(view->image + view->names + (size_t)index * 4);
  if (offset >= view->size - view->start) return NULL;
  offset += view->start;
  name = view->image + offset;
  end = (const uint8_t *)memchr(name, 0, view->size - offset);
  if (!end) return NULL;
  ordinal = view->image + view->ordinals + (size_t)index * 2;
  *length = (uint32_t)(end - name);
  *function = (uint32_t)ordinal[0] | ((uint32_t)ordinal[1] << 8);
  return (const char *)name;
}

/* The guest address of export @ordinal in the big-endian table of a XEX, at
 * @table in the image:
 *   0x20  the upper half of the address the entries count from
 *   0x24  number of entries
 *   0x28  the ordinal of the first
 *   0x2C  the entries, four bytes each
 * Returns 0 when it has none. */
static INLINE int xe_xex_export_address(const uint8_t *image, uint32_t size,
    uint32_t table, uint16_t ordinal, uint32_t *address) {
  const uint8_t *data;
  uint32_t index;
  if (!image || table > size || size - table < 0x2C) return 0;
  data = image + table;
  index = (ordinal - xe_xex_exports_be32(data + 0x28)) & 0xFFFFu;
  if (index >= xe_xex_exports_be32(data + 0x24) ||
      index >= (size - table - 0x2C) / 4)
    return 0;
  *address = xe_xex_exports_be32(data + 0x2C + (size_t)index * 4) +
      (xe_xex_exports_be32(data + 0x20) << 16);
  return 1;
}

/* The text of an optional header that is one: its size, itself included, and
 * then characters that need not end in a zero. The header the size is from
 * has been checked to hold that much. */
static INLINE const char *xe_xex_header_text(const uint8_t *header,
    uint32_t *length) {
  uint32_t size = header ? xe_xex_exports_be32(header) : 0;
  const uint8_t *end;
  if (size <= 4) {
    *length = 0;
    return "";
  }
  end = (const uint8_t *)memchr(header + 4, 0, size - 4);
  *length = end ? (uint32_t)(end - (header + 4)) : size - 4;
  return (const char *)(header + 4);
}

#endif
