/* Resolve output copied to where the CPU can read it by the submission that
 * makes it, so a read waits for that submission and not for all the GPU has
 * been given since. The copies go around one buffer; which part holds what is
 * kept here. The caller serializes; nothing here waits or allocates.
 * MSVC C89. */
#ifndef XE_CORE_RESOLVE_STAGED_H
#define XE_CORE_RESOLVE_STAGED_H
#include <stdint.h>
#include <string.h>
#include <retro_inline.h>

#define XE_RESOLVE_STAGED_BYTES   (32u << 20)
/* No more than this of it for one, so that a few frames have room. */
#define XE_RESOLVE_STAGED_LARGEST (8u << 20)
#define XE_RESOLVE_STAGED_COUNT   32u

typedef struct xe_resolve_staged_copy {
  uint64_t key;        /* the destination; 0: replaced, nobody reads it */
  uint64_t submission; /* that writes it */
  uint32_t base, size; /* whole guest pages; no bytes where the resolve
                        * wrote guest memory itself */
  uint32_t offset;     /* in the buffer */
} xe_resolve_staged_copy;

typedef struct xe_resolve_staged {
  xe_resolve_staged_copy copies[XE_RESOLVE_STAGED_COUNT]; /* a ring */
  uint32_t first, count;
  uint32_t next; /* where in the buffer the next one goes */
} xe_resolve_staged;

static INLINE void xe_resolve_staged_reset(xe_resolve_staged *s)
{
  memset(s, 0, sizeof(*s));
}

/* Nobody reads @key's copies any more. */
static INLINE void xe_resolve_staged_drop(xe_resolve_staged *s, uint64_t key)
{
  uint32_t i;
  for (i = 0; i < s->count; ++i)
  {
    xe_resolve_staged_copy *copy =
        &s->copies[(s->first + i) % XE_RESOLVE_STAGED_COUNT];
    if (copy->key == key) copy->key = 0;
  }
}

/* A place for the output of @submission at @address, in whole pages, in the
 * room of the oldest ones; @bytes is 0 for one to only wait for. NULL when it
 * is too large or the GPU, @completed so far, still writes what is there. */
static INLINE const xe_resolve_staged_copy *xe_resolve_staged_place(
    xe_resolve_staged *s, uint64_t key, uint64_t submission,
    uint64_t completed, uint32_t address, uint32_t length, int bytes)
{
  xe_resolve_staged_copy *copy;
  uint32_t base, size, offset, live, i;
  if (!key || !length || length > XE_RESOLVE_STAGED_LARGEST ||
      address > UINT32_MAX - length) return NULL;
  base = address & ~4095u;
  size = ((address - base) + length + 4095u) & ~4095u;
  if (size > XE_RESOLVE_STAGED_LARGEST) return NULL;
  if (!bytes) size = 0;
  offset = s->next;
  if (size > XE_RESOLVE_STAGED_BYTES - offset) offset = 0;
  /* The oldest go until none that is left has any of this room. They are in
   * the order of their submissions. */
  live = s->count;
  for (i = 0; i < s->count; ++i)
  {
    const xe_resolve_staged_copy *old =
        &s->copies[(s->first + i) % XE_RESOLVE_STAGED_COUNT];
    if ((size && old->size && old->offset < offset + size &&
         offset < old->offset + old->size) ||
        (!i && s->count == XE_RESOLVE_STAGED_COUNT))
    {
      if (old->submission > completed) return NULL;
      live = s->count - i - 1;
    }
  }
  s->first = (s->first + s->count - live) % XE_RESOLVE_STAGED_COUNT;
  s->count = live;
  xe_resolve_staged_drop(s, key);
  copy = &s->copies[(s->first + s->count++) % XE_RESOLVE_STAGED_COUNT];
  copy->key = key;
  copy->submission = submission;
  copy->base = base;
  copy->size = size;
  copy->offset = offset;
  if (size) s->next = offset + size;
  return copy;
}

/* The output of @key from @submission, or NULL. Good until the next place. */
static INLINE const xe_resolve_staged_copy *xe_resolve_staged_find(
    const xe_resolve_staged *s, uint64_t key, uint64_t submission)
{
  uint32_t i;
  for (i = s->count; key && i--;)
  {
    const xe_resolve_staged_copy *copy =
        &s->copies[(s->first + i) % XE_RESOLVE_STAGED_COUNT];
    if (copy->key == key && copy->submission == submission) return copy;
  }
  return NULL;
}

/* Where in the buffer @size bytes of guest memory at @address are; 0 when the
 * copy does not have all of them. */
static INLINE int xe_resolve_staged_at(const xe_resolve_staged_copy *copy,
    uint32_t address, uint32_t size, uint32_t *offset)
{
  if (address < copy->base || size > copy->size ||
      address - copy->base > copy->size - size) return 0;
  *offset = copy->offset + (address - copy->base);
  return 1;
}

#endif
