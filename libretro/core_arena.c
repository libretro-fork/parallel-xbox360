#include "core_arena.h"

#include <stdlib.h>
#include <string.h>

/* The header takes a whole number of alignments, so the bytes after it are
 * aligned as the allocation is. */
#define XE_ARENA_HEADER \
  ((sizeof(xe_arena_chunk) + XE_ARENA_ALIGN - 1) & \
   ~(size_t)(XE_ARENA_ALIGN - 1))

static xe_arena_chunk *xe_arena_chunk_new(size_t capacity) {
  xe_arena_chunk *chunk;
  if (capacity > (size_t)-1 - XE_ARENA_HEADER) return NULL;
  chunk = (xe_arena_chunk *)malloc(XE_ARENA_HEADER + capacity);
  if (!chunk) return NULL;
  chunk->next = NULL;
  chunk->buffer = (uint8_t *)chunk + XE_ARENA_HEADER;
  chunk->capacity = capacity;
  chunk->offset = 0;
  return chunk;
}

void xe_arena_init(xe_arena *arena, size_t chunk_size) {
  arena->chunk_size = chunk_size;
  arena->head = NULL;
  arena->active = NULL;
}

void xe_arena_close(xe_arena *arena) {
  xe_arena_chunk *chunk = arena->head;
  while (chunk) {
    xe_arena_chunk *next = chunk->next;
    free(chunk);
    chunk = next;
  }
  arena->head = NULL;
  arena->active = NULL;
}

void *xe_arena_alloc_slow(xe_arena *arena, size_t size, size_t align) {
  /* Chunks start aligned, so a fresh one needs no padding. One larger than
   * the usual chunk gets a chunk of its own size. */
  xe_arena_chunk *chunk = arena->active;
  size_t need;
  uint8_t *p;
  (void)align;
  if (size > (size_t)-1 - XE_ARENA_SLACK) return NULL;
  need = size + XE_ARENA_SLACK;
  for (;;) {
    xe_arena_chunk *next = chunk ? chunk->next : arena->head;
    if (!next) {
      next = xe_arena_chunk_new(need > arena->chunk_size
          ? need : arena->chunk_size);
      if (!next) return NULL;
      if (chunk) chunk->next = next;
      else arena->head = next;
    }
    /* Passed over or taken, it holds nothing from before the reset. */
    next->offset = 0;
    chunk = next;
    arena->active = chunk;
    if (chunk->capacity >= need) break;
  }
  p = chunk->buffer;
  chunk->offset = size;
  return p;
}

size_t xe_arena_size(const xe_arena *arena) {
  const xe_arena_chunk *chunk = arena->head;
  size_t total = 0;
  while (chunk) {
    total += chunk->offset;
    if (chunk == arena->active) break;
    chunk = chunk->next;
  }
  return total;
}

size_t xe_arena_copy(const xe_arena *arena, void *out, size_t capacity) {
  const xe_arena_chunk *chunk = arena->head;
  uint8_t *p = (uint8_t *)out;
  size_t total = 0;
  while (chunk && total < capacity) {
    size_t count = chunk->offset;
    if (count > capacity - total) count = capacity - total;
    memcpy(p + total, chunk->buffer, count);
    total += count;
    if (chunk == arena->active) break;
    chunk = chunk->next;
  }
  return total;
}

void xe_arena_debug_fill(xe_arena *arena) {
  xe_arena_chunk *chunk = arena->head;
  while (chunk) {
    memset(chunk->buffer, 0xCD, chunk->capacity);
    chunk = chunk->next;
  }
}
