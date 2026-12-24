/* Which of the kernel's objects stands for one that a title made itself, in
 * its own memory: the handle by the guest address. A title sets such an object
 * up again with plain writes, which wipe the handle kept in it, and this is
 * how the one that stood for it is found then. Open addressing; the rows only
 * ever grow, and one whose object is gone is given to the next object at the
 * address. The caller serializes. MSVC C89. */
#ifndef XE_CORE_NATIVE_OBJECTS_H
#define XE_CORE_NATIVE_OBJECTS_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <retro_inline.h>

#ifndef XE_NATIVE_OBJECTS_FIRST
#define XE_NATIVE_OBJECTS_FIRST 4096u /* a power of two */
#endif

typedef struct xe_native_row {
  uint32_t address; /* 0: free */
  uint32_t handle;
} xe_native_row;

typedef struct xe_native_objects {
  xe_native_row *rows;
  uint32_t capacity, count;
} xe_native_objects;

static INLINE void xe_native_objects_free(xe_native_objects *s)
{
  free(s->rows);
  s->rows = NULL;
  s->capacity = s->count = 0;
}

/* The address's row, or the free one it would get. */
static INLINE xe_native_row *xe_native_objects_row(const xe_native_objects *s,
    uint32_t address)
{
  uint32_t at = (address >> 2) * 0x9E3779B1u;
  at = (at ^ (at >> 15)) & (s->capacity - 1);
  while (s->rows[at].address && s->rows[at].address != address)
    at = (at + 1) & (s->capacity - 1);
  return &s->rows[at];
}

/* The handle last put there, or 0. */
static INLINE uint32_t xe_native_objects_find(const xe_native_objects *s,
    uint32_t address)
{
  return s->capacity && address ? xe_native_objects_row(s, address)->handle : 0;
}

/* 0 when there is no memory for it: it is not found again then, no more. */
static INLINE int xe_native_objects_put(xe_native_objects *s,
    uint32_t address, uint32_t handle)
{
  xe_native_row *row;
  if (!address) return 0;
  /* Never more than half full. */
  if (s->count >= s->capacity / 2)
  {
    xe_native_objects grown;
    uint32_t i;
    grown.capacity = s->capacity ? s->capacity * 2 : XE_NATIVE_OBJECTS_FIRST;
    grown.count = s->count;
    grown.rows = (xe_native_row *)calloc(grown.capacity, sizeof(*grown.rows));
    if (!grown.rows)
    {
      /* One row has to stay free for a search to end. */
      if (s->count + 1 >= s->capacity) return 0;
    }
    else
    {
      for (i = 0; i < s->capacity; ++i)
        if (s->rows[i].address)
          *xe_native_objects_row(&grown, s->rows[i].address) = s->rows[i];
      free(s->rows);
      *s = grown;
    }
  }
  row = xe_native_objects_row(s, address);
  if (!row->address) ++s->count;
  row->address = address;
  row->handle = handle;
  return 1;
}

#endif
