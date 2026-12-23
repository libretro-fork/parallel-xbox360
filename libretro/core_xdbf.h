#ifndef XE_CORE_XDBF_H
#define XE_CORE_XDBF_H
/* An XDBF file (a title's SPA, a profile's GPD) as a file somebody else
 * wrote: where its tables and data lie, which entries are inside it, and a
 * cursor that reads a section and stops at its end. */
#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

#define XE_XDBF_MAGIC 0x58444246u /* "XDBF" */
#define XE_XDBF_HEADER_BYTES 24u
#define XE_XDBF_ENTRY_BYTES 18u
#define XE_XDBF_FREE_BYTES 8u
#define XE_XDBF_SECTION_BYTES 12u

struct xe_xdbf_layout {
  uint32_t entry_count; /* entry table rows, used or not */
  uint32_t entry_used;
  uint32_t free_count; /* free table rows, used or not */
  uint32_t free_used;
  size_t free_offset; /* the free table, from the file's start */
  size_t data_offset; /* what entry offsets count from */
  uint32_t data_bytes; /* file left after the tables */
};

static INLINE uint32_t xe_xdbf_be16(const uint8_t *p) {
  return ((uint32_t)p[0] << 8) | p[1];
}

static INLINE uint32_t xe_xdbf_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | p[3];
}

/* 0 when the file is no XDBF or its tables are not all inside it. */
static INLINE int xe_xdbf_layout_read(const uint8_t *file, size_t size,
                                      struct xe_xdbf_layout *out) {
  uint32_t entry_count, entry_used, free_count, free_used;
  size_t room;
  if (!file || size < XE_XDBF_HEADER_BYTES) {
    return 0;
  }
  if (xe_xdbf_be32(file) != XE_XDBF_MAGIC) {
    return 0;
  }
  entry_count = xe_xdbf_be32(file + 8);
  entry_used = xe_xdbf_be32(file + 12);
  free_count = xe_xdbf_be32(file + 16);
  free_used = xe_xdbf_be32(file + 20);
  room = size - XE_XDBF_HEADER_BYTES;
  if (entry_count > room / XE_XDBF_ENTRY_BYTES) {
    return 0;
  }
  room -= (size_t)entry_count * XE_XDBF_ENTRY_BYTES;
  if (free_count > room / XE_XDBF_FREE_BYTES) {
    return 0;
  }
  room -= (size_t)free_count * XE_XDBF_FREE_BYTES;
  /* No more rows are used than there are. */
  out->entry_count = entry_count;
  out->entry_used = entry_used < entry_count ? entry_used : entry_count;
  out->free_count = free_count;
  out->free_used = free_used < free_count ? free_used : free_count;
  out->free_offset =
      XE_XDBF_HEADER_BYTES + (size_t)entry_count * XE_XDBF_ENTRY_BYTES;
  out->data_offset = size - room;
  out->data_bytes = room > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)room;
  return 1;
}

/* Whether size bytes at offset are inside data_bytes. */
static INLINE int xe_xdbf_span_ok(uint32_t data_bytes, uint32_t offset,
                                  uint32_t size) {
  return offset <= data_bytes && size <= data_bytes - offset;
}

/* Raises *end to the end of size bytes at offset. 0 when that end does not
 * fit 32 bits; *end is then as it was. */
static INLINE int xe_xdbf_extent(uint32_t *end, uint32_t offset,
                                 uint32_t size) {
  if (size > 0xFFFFFFFFu - offset) {
    return 0;
  }
  if (offset + size > *end) {
    *end = offset + size;
  }
  return 1;
}

/* Rows a table needs for used entries: what it has when that is enough,
 * else used rounded up to a multiple of step. 0 when that does not fit. */
static INLINE uint32_t xe_xdbf_table_count(uint32_t have, uint32_t used,
                                           uint32_t step) {
  uint32_t rest;
  if (have >= used) {
    return have;
  }
  if (!step) {
    return used;
  }
  rest = used % step;
  if (!rest) {
    return used;
  }
  if (step - rest > 0xFFFFFFFFu - used) {
    return 0;
  }
  return used + (step - rest);
}

/* The size of a file with these tables and this much data. 0 when it does
 * not fit 32 bits. */
static INLINE int xe_xdbf_file_bytes(uint32_t entry_count, uint32_t free_count,
                                     uint32_t data_bytes, uint32_t *total) {
  uint32_t room = 0xFFFFFFFFu - XE_XDBF_HEADER_BYTES;
  if (entry_count > room / XE_XDBF_ENTRY_BYTES) {
    return 0;
  }
  room -= entry_count * XE_XDBF_ENTRY_BYTES;
  if (free_count > room / XE_XDBF_FREE_BYTES) {
    return 0;
  }
  room -= free_count * XE_XDBF_FREE_BYTES;
  if (data_bytes > room) {
    return 0;
  }
  *total = 0xFFFFFFFFu - (room - data_bytes);
  return 1;
}

/* Reads forward through one entry's bytes. A read that does not fit leaves
 * the cursor where it was. */
struct xe_xdbf_cursor {
  const uint8_t *data;
  size_t size;
  size_t at;
};

static INLINE void xe_xdbf_cursor_set(struct xe_xdbf_cursor *c,
                                      const uint8_t *data, size_t size) {
  c->data = data;
  c->size = data ? size : 0;
  c->at = 0;
}

static INLINE size_t xe_xdbf_left(const struct xe_xdbf_cursor *c) {
  return c->size - c->at;
}

/* The next bytes, or NULL when fewer are left. */
static INLINE const uint8_t *xe_xdbf_take(struct xe_xdbf_cursor *c,
                                          size_t bytes) {
  const uint8_t *p;
  if (bytes > c->size - c->at) {
    return NULL;
  }
  p = c->data + c->at;
  c->at += bytes;
  return p;
}

/* How many of count records of each bytes are left to read. */
static INLINE size_t xe_xdbf_fit(const struct xe_xdbf_cursor *c, size_t count,
                                 size_t each) {
  size_t have;
  if (!each) {
    return 0;
  }
  have = (c->size - c->at) / each;
  return count < have ? count : have;
}

/* count records of each bytes, or NULL when not all are left. */
static INLINE const uint8_t *xe_xdbf_take_array(struct xe_xdbf_cursor *c,
                                                size_t count, size_t each) {
  if (!each || count > (c->size - c->at) / each) {
    return NULL;
  }
  return xe_xdbf_take(c, count * each);
}

static INLINE int xe_xdbf_take_u16(struct xe_xdbf_cursor *c, uint32_t *value) {
  const uint8_t *p = xe_xdbf_take(c, 2);
  if (!p) {
    return 0;
  }
  *value = xe_xdbf_be16(p);
  return 1;
}

static INLINE int xe_xdbf_take_u32(struct xe_xdbf_cursor *c, uint32_t *value) {
  const uint8_t *p = xe_xdbf_take(c, 4);
  if (!p) {
    return 0;
  }
  *value = xe_xdbf_be32(p);
  return 1;
}

/* A section header: magic, version, size. 0 when it is not all there or the
 * magic is another section's; the cursor is then where it was. */
static INLINE int xe_xdbf_take_section(struct xe_xdbf_cursor *c,
                                       uint32_t magic, uint32_t *size) {
  if (c->size - c->at < XE_XDBF_SECTION_BYTES) {
    return 0;
  }
  if (xe_xdbf_be32(c->data + c->at) != magic) {
    return 0;
  }
  if (size) {
    *size = xe_xdbf_be32(c->data + c->at + 8);
  }
  c->at += XE_XDBF_SECTION_BYTES;
  return 1;
}

/* Moves to the end of a section that began at start and gives its size as
 * the file does, the magic not counted. Only forward, so that a file cannot
 * have the same bytes read again and again, and only inside the entry. */
static INLINE int xe_xdbf_section_end(struct xe_xdbf_cursor *c, size_t start,
                                      uint32_t size) {
  size_t end;
  if (start > c->size || (size_t)size > c->size - start ||
      c->size - start - size < 4) {
    return 0;
  }
  end = start + size + 4;
  if (end < c->at) {
    return 0;
  }
  c->at = end;
  return 1;
}

#endif
