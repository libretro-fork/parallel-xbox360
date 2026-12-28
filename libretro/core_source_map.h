/* Which machine code came from which guest instruction of a function. It is
 * noted instruction by instruction into memory that the next function uses
 * again, and then kept in 4 bytes each, or 8 for a function too large for
 * that. */
#ifndef XE_CORE_SOURCE_MAP_H
#define XE_CORE_SOURCE_MAP_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

/* The guest's address in words from the function's start above the offset. */
#define XE_SOURCE_CODE_BITS 18
#define XE_SOURCE_CODE_MASK (((uint32_t)1 << XE_SOURCE_CODE_BITS) - 1)
#define XE_SOURCE_WORD_LIMIT ((uint32_t)1 << (32 - XE_SOURCE_CODE_BITS))

typedef struct xe_source_mark {
  uint32_t guest;
  uint32_t code; /* offset from where the function's code starts */
} xe_source_mark;

/* Zeroes are none. */
typedef struct xe_source_marks {
  xe_source_mark *marks;
  uint32_t count;
  uint32_t capacity;
  bool incomplete; /* there was no memory for one */
} xe_source_marks;

/* Zeroes are of no instructions. */
typedef struct xe_source_map {
  void *entries; /* uint32_t, or xe_source_mark if it is wide */
  uint32_t count;
  uint32_t start;
  bool wide;
} xe_source_map;

static INLINE void xe_source_marks_begin(xe_source_marks *m) {
  m->count = 0;
  m->incomplete = false;
}

/* Offsets never go down. */
static INLINE void xe_source_marks_add(xe_source_marks *m, uint32_t guest,
    uint32_t code) {
  if (m->count == m->capacity) {
    const uint32_t capacity = m->capacity ? m->capacity * 2 : 1024;
    xe_source_mark *marks = NULL;
    if (m->capacity < 0x4000000u)
      marks = (xe_source_mark *)realloc(m->marks,
          (size_t)capacity * sizeof(*marks));
    if (!marks) {
      m->incomplete = true;
      return;
    }
    m->marks = marks;
    m->capacity = capacity;
  }
  m->marks[m->count].guest = guest;
  m->marks[m->count++].code = code;
}

static INLINE void xe_source_marks_free(xe_source_marks *m) {
  free(m->marks);
  memset(m, 0, sizeof(*m));
}

static INLINE void xe_source_map_free(xe_source_map *map) {
  free(map->entries);
  memset(map, 0, sizeof(*map));
}

/* What was noted, for the function at @start, in place of what @map had. It
 * is of no instructions without memory for all of them. */
static INLINE void xe_source_map_set(xe_source_map *map,
    const xe_source_marks *m, uint32_t start) {
  uint32_t i;
  xe_source_map_free(map);
  map->start = start;
  if (!m->count || m->incomplete) return;
  for (i = 0; i < m->count && !map->wide; ++i) {
    const uint32_t offset = m->marks[i].guest - start;
    map->wide = (offset & 3) || offset / 4 >= XE_SOURCE_WORD_LIMIT ||
        m->marks[i].code > XE_SOURCE_CODE_MASK;
  }
  map->entries = malloc((size_t)m->count *
      (map->wide ? sizeof(xe_source_mark) : sizeof(uint32_t)));
  if (!map->entries) return;
  map->count = m->count;
  if (map->wide) {
    memcpy(map->entries, m->marks, (size_t)m->count * sizeof(xe_source_mark));
  } else {
    uint32_t *entries = (uint32_t *)map->entries;
    for (i = 0; i < m->count; ++i)
      entries[i] = (m->marks[i].guest - start) / 4 << XE_SOURCE_CODE_BITS |
          m->marks[i].code;
  }
}

static INLINE xe_source_mark xe_source_map_at_(const xe_source_map *map,
    uint32_t index) {
  xe_source_mark mark;
  if (map->wide) {
    mark = ((const xe_source_mark *)map->entries)[index];
  } else {
    const uint32_t entry = ((const uint32_t *)map->entries)[index];
    mark.guest = map->start + (entry >> XE_SOURCE_CODE_BITS) * 4;
    mark.code = entry & XE_SOURCE_CODE_MASK;
  }
  return mark;
}

/* Where the code of the guest's instruction starts. False if it has none. */
static INLINE bool xe_source_map_code(const xe_source_map *map,
    uint32_t guest, uint32_t *code) {
  uint32_t i;
  /* Blocks may lie in another order than the guest's. */
  for (i = 0; i < map->count; ++i) {
    const xe_source_mark mark = xe_source_map_at_(map, i);
    if (mark.guest == guest) {
      *code = mark.code;
      return true;
    }
  }
  return false;
}

/* The guest's instruction that the code at an offset is of, which is its first
 * for what is in front of that. False if there are none. */
static INLINE bool xe_source_map_guest(const xe_source_map *map,
    uint32_t code, uint32_t *guest) {
  uint32_t low = 0, high = map->count;
  if (!map->count) return false;
  /* The last one that starts there or before it. */
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2;
    if (xe_source_map_at_(map, middle).code <= code)
      low = middle + 1;
    else
      high = middle;
  }
  *guest = xe_source_map_at_(map, low ? low - 1 : 0).guest;
  return true;
}

#endif
