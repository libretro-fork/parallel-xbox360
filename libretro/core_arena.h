#ifndef XENIA_LIBRETRO_CORE_ARENA_H_
#define XENIA_LIBRETRO_CORE_ARENA_H_

#include <stddef.h>
#include <stdint.h>

#include <retro_common_api.h>
#include <retro_inline.h>

RETRO_BEGIN_DECLS

/* Bump allocation out of a chain of chunks that is kept from one use to the
 * next: the JIT's per-function storage. Resetting frees nothing, so after
 * the first functions a compile allocates no memory of its own. Each chunk
 * is one allocation, its header in front of its bytes. Not for sharing
 * between threads. */

/* Left unused at the end of every chunk, for callers that write a little
 * past what they asked for before giving it back with xe_arena_rewind. */
#define XE_ARENA_SLACK 4096
/* The most an allocation may be aligned to; chunks are aligned to it. */
#define XE_ARENA_ALIGN 16

typedef struct xe_arena_chunk {
  struct xe_arena_chunk *next;
  uint8_t *buffer;
  size_t capacity;
  size_t offset;
} xe_arena_chunk;

typedef struct xe_arena {
  size_t chunk_size;
  xe_arena_chunk *head;
  xe_arena_chunk *active;
} xe_arena;

void xe_arena_init(xe_arena *arena, size_t chunk_size);
/* Frees every chunk. */
void xe_arena_close(xe_arena *arena);
/* Moves on to a chunk with room for @size bytes at @align, the next kept
 * one that has it or a new one, and allocates from it. NULL with nothing
 * changed when memory for a new chunk cannot be had. */
void *xe_arena_alloc_slow(xe_arena *arena, size_t size, size_t align);
/* The bytes allocated since the last reset. */
size_t xe_arena_size(const xe_arena *arena);
/* Copies up to @capacity of those bytes to @out, in order, and returns how
 * many. */
size_t xe_arena_copy(const xe_arena *arena, void *out, size_t capacity);
/* Fills every chunk with 0xCD, to show up use after a reset. */
void xe_arena_debug_fill(xe_arena *arena);

/* Everything allocated is given up and the chunks are kept. */
static INLINE void xe_arena_reset(xe_arena *arena) {
  arena->active = arena->head;
  if (arena->active) arena->active->offset = 0;
}

/* @size bytes at @align, a power of two up to XE_ARENA_ALIGN. NULL only
 * when a new chunk was needed and could not be had. */
static INLINE void *xe_arena_alloc(xe_arena *arena, size_t size,
    size_t align) {
  xe_arena_chunk *chunk = arena->active;
  if (chunk) {
    size_t padding = (align - (chunk->offset & (align - 1))) & (align - 1);
    if (chunk->capacity - chunk->offset >= size + padding + XE_ARENA_SLACK) {
      uint8_t *p = chunk->buffer + chunk->offset + padding;
      chunk->offset += padding + size;
      return p;
    }
  }
  return xe_arena_alloc_slow(arena, size, align);
}

/* Gives back the last @size bytes allocated; padding in front of them, if
 * any, stays allocated. */
static INLINE void xe_arena_rewind(xe_arena *arena, size_t size) {
  arena->active->offset -= size;
}

RETRO_END_DECLS

#endif
