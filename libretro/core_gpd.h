#ifndef XE_CORE_GPD_H
#define XE_CORE_GPD_H
/* A GPD of a profile, which is an XDBF file that entries are added to and
 * replaced in. What was in the file stays in its memory, and what is put in
 * has memory of its own, so an entry's bytes do not move until the entry is
 * replaced by one of another size. No locking. */
#include <stdlib.h>
#include <string.h>

#include <boolean.h>

#include "libretro/core_xdbf.h"

#define XE_GPD_ROWS 512u /* tables have a multiple of it */

typedef struct xe_gpd_entry {
  uint8_t *data;
  uint64_t id;
  uint32_t offset; /* in the file's data */
  uint32_t size;
  uint32_t section;
  bool own; /* the data is not in the file's memory */
} xe_gpd_entry;

typedef struct xe_gpd_gap {
  uint32_t offset, size;
} xe_gpd_gap;

/* Zeroes are one that did not load, which entries can be put into as well. */
typedef struct xe_gpd {
  uint8_t *file;
  xe_gpd_entry *entries;
  uint32_t count, capacity;
  /* The last one is all that is behind the data. */
  xe_gpd_gap *gaps;
  uint32_t gap_count, gap_capacity;
  uint32_t version;
  uint32_t entry_rows, gap_rows; /* the tables have, used or not */
  bool changed; /* since it was loaded or saved */
} xe_gpd;

static INLINE void xe_gpd_free(xe_gpd *g) {
  uint32_t i;
  for (i = 0; i < g->count; ++i)
    if (g->entries[i].own) free(g->entries[i].data);
  free(g->entries);
  free(g->gaps);
  free(g->file);
  memset(g, 0, sizeof(*g));
}

/* Room for that many more. */
static INLINE bool xe_gpd_reserve_(xe_gpd *g, uint32_t entries,
    uint32_t gaps) {
  if (entries > g->capacity - g->count) {
    const uint32_t capacity = g->count + entries + g->count / 2 + 16;
    xe_gpd_entry *larger;
    if (capacity < g->count || capacity > 0x2000000u) return false;
    larger = (xe_gpd_entry *)realloc(g->entries,
        (size_t)capacity * sizeof(*larger));
    if (!larger) return false;
    g->entries = larger;
    g->capacity = capacity;
  }
  if (gaps > g->gap_capacity - g->gap_count) {
    const uint32_t capacity = g->gap_count + gaps + g->gap_count / 2 + 16;
    xe_gpd_gap *larger;
    if (capacity < g->gap_count || capacity > 0x4000000u) return false;
    larger = (xe_gpd_gap *)realloc(g->gaps,
        (size_t)capacity * sizeof(*larger));
    if (!larger) return false;
    g->gaps = larger;
    g->gap_capacity = capacity;
  }
  return true;
}

static INLINE void xe_gpd_end_gap_(xe_gpd *g, uint32_t end) {
  g->gaps[g->gap_count].offset = end;
  g->gaps[g->gap_count++].size = 0xFFFFFFFFu - end;
}

/* An empty one, in place of nothing. */
static INLINE bool xe_gpd_new(xe_gpd *g) {
  memset(g, 0, sizeof(*g));
  if (!xe_gpd_reserve_(g, 0, 1)) return false;
  g->version = 0x10000;
  g->entry_rows = g->gap_rows = XE_GPD_ROWS;
  xe_gpd_end_gap_(g, 0);
  return true;
}

/* In place of nothing. Takes @file, from malloc, which somebody else may have
 * written: of it are only the entries that lie inside it. False if it is no
 * GPD or without memory. */
static INLINE bool xe_gpd_load(xe_gpd *g, uint8_t *file, size_t size) {
  struct xe_xdbf_layout layout;
  uint32_t i, end = 0;
  memset(g, 0, sizeof(*g));
  if (!xe_xdbf_layout_read(file, size, &layout) ||
      !xe_gpd_reserve_(g, layout.entry_used, layout.free_used + 1)) {
    xe_gpd_free(g);
    free(file);
    return false;
  }
  g->file = file;
  g->version = xe_xdbf_be32(file + 4);
  g->entry_rows = layout.entry_count;
  g->gap_rows = layout.free_count;
  for (i = 0; i < layout.entry_used; ++i) {
    const uint8_t *row = file + XE_XDBF_HEADER_BYTES +
        (size_t)i * XE_XDBF_ENTRY_BYTES;
    xe_gpd_entry *entry = &g->entries[g->count];
    entry->offset = xe_xdbf_be32(row + 10);
    entry->size = xe_xdbf_be32(row + 14);
    if (!xe_xdbf_span_ok(layout.data_bytes, entry->offset, entry->size))
      continue;
    entry->section = xe_xdbf_be16(row);
    entry->id = (uint64_t)xe_xdbf_be32(row + 2) << 32 | xe_xdbf_be32(row + 6);
    entry->data = file + layout.data_offset + entry->offset;
    entry->own = false;
    xe_xdbf_extent(&end, entry->offset, entry->size);
    ++g->count;
  }
  for (i = 0; i < layout.free_used; ++i) {
    const uint8_t *row = file + layout.free_offset +
        (size_t)i * XE_XDBF_FREE_BYTES;
    xe_gpd_gap gap;
    gap.offset = xe_xdbf_be32(row);
    gap.size = xe_xdbf_be32(row + 4);
    if (!xe_xdbf_span_ok(layout.data_bytes, gap.offset, gap.size)) {
      /* The last one runs to the end of the address space. */
      if (i + 1 == layout.free_used && gap.offset <= layout.data_bytes)
        xe_xdbf_extent(&end, gap.offset, 0);
    } else if (gap.size) {
      g->gaps[g->gap_count++] = gap;
      xe_xdbf_extent(&end, gap.offset, gap.size);
    }
  }
  xe_gpd_end_gap_(g, end);
  return true;
}

/* NULL if there is none. */
static INLINE xe_gpd_entry *xe_gpd_find(const xe_gpd *g, uint32_t section,
    uint64_t id) {
  uint32_t i;
  for (i = 0; i < g->count; ++i)
    if (g->entries[i].id == id && g->entries[i].section == section)
      return &g->entries[i];
  return NULL;
}

/* The next of a section with @least bytes from a @cursor of 0 on, up to NULL.
 * The two entries that a console keeps in each for its server are none. */
static INLINE xe_gpd_entry *xe_gpd_next(const xe_gpd *g, uint32_t section,
    uint32_t least, uint32_t *cursor) {
  while (*cursor < g->count) {
    xe_gpd_entry *entry = &g->entries[(*cursor)++];
    if (entry->section == section && entry->size >= least &&
        entry->id != ((uint64_t)1 << 32) && entry->id != ((uint64_t)2 << 32))
      return entry;
  }
  return NULL;
}

/* Zeroes for an entry, in place of one that is there, to be written to. NULL
 * without memory or room, and then all is as it was. */
static INLINE uint8_t *xe_gpd_put(xe_gpd *g, uint32_t section, uint64_t id,
    uint32_t size) {
  xe_gpd_entry *entry = xe_gpd_find(g, section, id);
  xe_gpd_entry added;
  uint32_t i, best;
  if (entry && entry->size == size) {
    if (size) memset(entry->data, 0, size);
    g->changed = true;
    return entry->data;
  }
  if (!xe_gpd_reserve_(g, 1, 2)) return NULL;
  added.section = section;
  added.id = id;
  added.size = size;
  added.own = true;
  added.data = (uint8_t *)calloc(1, size ? size : 1);
  if (!added.data) return NULL;
  if (!g->gap_count) {
    uint32_t end = 0;
    for (i = 0; i < g->count; ++i)
      xe_xdbf_extent(&end, g->entries[i].offset, g->entries[i].size);
    xe_gpd_end_gap_(g, end);
  }
  /* A gap of just the size, or else the first that is larger. */
  best = g->gap_count;
  for (i = 0; i < g->gap_count; ++i) {
    if (g->gaps[i].size == size && i + 1 < g->gap_count) {
      best = i;
      break;
    }
    if (g->gaps[i].size >= size && best == g->gap_count) best = i;
  }
  if (best == g->gap_count) {
    free(added.data);
    return NULL;
  }
  added.offset = g->gaps[best].offset;
  g->gaps[best].offset += size;
  g->gaps[best].size -= size;
  if (!g->gaps[best].size && best + 1 < g->gap_count) {
    memmove(&g->gaps[best], &g->gaps[best + 1],
        (size_t)(g->gap_count - best - 1) * sizeof(*g->gaps));
    --g->gap_count;
  }
  entry = xe_gpd_find(g, section, id);
  if (entry) {
    if (entry->size) {
      memmove(&g->gaps[1], &g->gaps[0],
          (size_t)g->gap_count * sizeof(*g->gaps));
      g->gaps[0].offset = entry->offset;
      g->gaps[0].size = entry->size;
      ++g->gap_count;
    }
    if (entry->own) free(entry->data);
    *entry = added;
  } else {
    g->entries[g->count++] = added;
  }
  g->changed = true;
  return added.data;
}

static INLINE uint8_t *xe_gpd_put32_(uint8_t *p, uint32_t value) {
  p[0] = (uint8_t)(value >> 24);
  p[1] = (uint8_t)(value >> 16);
  p[2] = (uint8_t)(value >> 8);
  p[3] = (uint8_t)value;
  return p + 4;
}

static INLINE int xe_gpd_order_(const void *a, const void *b) {
  const xe_gpd_entry *x = *(xe_gpd_entry *const *)a;
  const xe_gpd_entry *y = *(xe_gpd_entry *const *)b;
  if (x->section != y->section) return x->section < y->section ? -1 : 1;
  return x->id < y->id ? -1 : x->id > y->id;
}

/* The file, from malloc, or NULL without memory or if it would not fit into
 * 4 GB. Its entries are in the order of their sections and ids. */
static INLINE uint8_t *xe_gpd_save(const xe_gpd *g, size_t *size) {
  const uint32_t rows =
      xe_xdbf_table_count(g->entry_rows, g->count, XE_GPD_ROWS);
  const uint32_t gap_rows =
      xe_xdbf_table_count(g->gap_rows, g->gap_count, XE_GPD_ROWS);
  uint32_t i, bytes, data_bytes =
      g->gap_count ? g->gaps[g->gap_count - 1].offset : 0;
  const xe_gpd_entry **order;
  uint8_t *file, *p, *data;
  for (i = 0; i < g->count; ++i)
    if (!xe_xdbf_extent(&data_bytes, g->entries[i].offset,
            g->entries[i].size)) return NULL;
  if (rows < g->count || gap_rows < g->gap_count ||
      !xe_xdbf_file_bytes(rows, gap_rows, data_bytes, &bytes)) return NULL;
  order = (const xe_gpd_entry **)malloc(
      ((size_t)g->count + 1) * sizeof(*order));
  if (!order) return NULL;
  /* Zeroes, which the rows not used and the gaps are. */
  file = (uint8_t *)calloc(1, bytes);
  if (!file) {
    free((void *)order);
    return NULL;
  }
  for (i = 0; i < g->count; ++i) order[i] = &g->entries[i];
  qsort((void *)order, g->count, sizeof(*order), xe_gpd_order_);
  p = xe_gpd_put32_(file, XE_XDBF_MAGIC);
  p = xe_gpd_put32_(p, g->version ? g->version : 0x10000);
  p = xe_gpd_put32_(p, rows);
  p = xe_gpd_put32_(p, g->count);
  p = xe_gpd_put32_(p, gap_rows);
  xe_gpd_put32_(p, g->gap_count);
  data = file + XE_XDBF_HEADER_BYTES + (size_t)rows * XE_XDBF_ENTRY_BYTES +
      (size_t)gap_rows * XE_XDBF_FREE_BYTES;
  p = file + XE_XDBF_HEADER_BYTES;
  for (i = 0; i < g->count; ++i) {
    const xe_gpd_entry *entry = order[i];
    *p++ = (uint8_t)(entry->section >> 8);
    *p++ = (uint8_t)entry->section;
    p = xe_gpd_put32_(p, (uint32_t)(entry->id >> 32));
    p = xe_gpd_put32_(p, (uint32_t)entry->id);
    p = xe_gpd_put32_(p, entry->offset);
    p = xe_gpd_put32_(p, entry->size);
    if (entry->size) memcpy(data + entry->offset, entry->data, entry->size);
  }
  p = file + XE_XDBF_HEADER_BYTES + (size_t)rows * XE_XDBF_ENTRY_BYTES;
  for (i = 0; i < g->gap_count; ++i) {
    p = xe_gpd_put32_(p, g->gaps[i].offset);
    p = xe_gpd_put32_(p, g->gaps[i].size);
  }
  free((void *)order);
  *size = bytes;
  return file;
}

#endif
