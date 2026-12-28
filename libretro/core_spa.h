#ifndef XE_CORE_SPA_H
#define XE_CORE_SPA_H
/* A title's SPA read where it lies: its sections, tables and strings. The
 * file is the title's, so a count is taken only as far as its records are
 * there. Nothing is copied and nothing allocated. */
#include <boolean.h>

#include "libretro/core_xdbf.h"

#define XE_SPA_METADATA 1u
#define XE_SPA_IMAGE 2u
#define XE_SPA_STRINGS 3u

typedef struct xe_spa {
  const uint8_t *file;
  struct xe_xdbf_layout layout; /* entry_used is 0 if it is no SPA */
} xe_spa;

/* False if it is none, and it then has nothing. */
static INLINE bool xe_spa_open(xe_spa *spa, const uint8_t *file,
    size_t size) {
  spa->file = file;
  if (xe_xdbf_layout_read(file, size, &spa->layout)) return true;
  spa->layout.entry_used = 0;
  return false;
}

/* The bytes of an entry, or NULL if there is none in the file. */
static INLINE const uint8_t *xe_spa_entry(const xe_spa *spa,
    uint32_t section, uint64_t id, uint32_t *size) {
  uint32_t i;
  for (i = 0; i < spa->layout.entry_used; ++i) {
    const uint8_t *row = spa->file + XE_XDBF_HEADER_BYTES +
        (size_t)i * XE_XDBF_ENTRY_BYTES;
    if (xe_xdbf_be32(row + 6) == (uint32_t)id &&
        xe_xdbf_be32(row + 2) == (uint32_t)(id >> 32) &&
        xe_xdbf_be16(row) == section) {
      const uint32_t offset = xe_xdbf_be32(row + 10);
      const uint32_t bytes = xe_xdbf_be32(row + 14);
      if (!xe_xdbf_span_ok(spa->layout.data_bytes, offset, bytes)) continue;
      *size = bytes;
      return spa->file + spa->layout.data_offset + offset;
    }
  }
  return NULL;
}

/* An entry that starts with a section's header, from behind that. */
static INLINE bool xe_spa_section(const xe_spa *spa, uint32_t section,
    uint64_t id, uint32_t magic, struct xe_xdbf_cursor *cursor) {
  uint32_t size = 0;
  const uint8_t *data = xe_spa_entry(spa, section, id, &size);
  if (!data) return false;
  xe_xdbf_cursor_set(cursor, data, size);
  return xe_xdbf_take_section(cursor, magic, NULL) != 0;
}

/* The records of a metadata section, whose id is its magic, behind a count of
 * 2 or 4 bytes. NULL without any. */
static INLINE const uint8_t *xe_spa_table(const xe_spa *spa, uint32_t id,
    uint32_t magic, bool wide_count, size_t record, uint32_t *count) {
  struct xe_xdbf_cursor cursor;
  *count = 0;
  if (!xe_spa_section(spa, XE_SPA_METADATA, id, magic, &cursor)) return NULL;
  if (!(wide_count ? xe_xdbf_take_u32(&cursor, count)
                   : xe_xdbf_take_u16(&cursor, count))) return NULL;
  *count = (uint32_t)xe_xdbf_fit(&cursor, *count, record);
  return *count ? xe_xdbf_take_array(&cursor, *count, record) : NULL;
}

/* A string of a language, not terminated, or NULL. Of several with one id it
 * is the last. */
static INLINE const char *xe_spa_string(const xe_spa *spa, uint32_t language,
    uint32_t id, uint32_t *length) {
  struct xe_xdbf_cursor cursor;
  const char *found = NULL;
  uint32_t count, of, bytes;
  if (!xe_spa_section(spa, XE_SPA_STRINGS, language, 0x58535452u /* XSTR */,
          &cursor) ||
      !xe_xdbf_take_u16(&cursor, &count)) return NULL;
  while (count-- && xe_xdbf_take_u16(&cursor, &of) &&
         xe_xdbf_take_u16(&cursor, &bytes)) {
    const uint8_t *text = xe_xdbf_take(&cursor, bytes);
    if (!text) break;
    if (of == id) {
      found = (const char *)text;
      *length = bytes;
    }
  }
  return found;
}

#endif
