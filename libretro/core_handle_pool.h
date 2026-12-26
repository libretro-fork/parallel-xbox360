/* Handles that are taken and given back one at a time, such as descriptors out
 * of the heaps they were made in. Each has a number that stays its own, and the
 * ones that are free are linked through their own entries, so that nothing is
 * allocated but for more handles than there were. One thread uses a pool. */
#ifndef XE_CORE_HANDLE_POOL_H
#define XE_CORE_HANDLE_POOL_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_HANDLE_POOL_MOST 0x1000000u

typedef struct xe_handle_pool_entry {
  uint64_t handle;
  uint32_t next_free; /* its number + 1, 0 for none */
  uint32_t taken;
} xe_handle_pool_entry;

/* Zeroes are an empty one without memory yet. */
typedef struct xe_handle_pool {
  xe_handle_pool_entry *entries;
  uint32_t capacity;
  uint32_t count;
  uint32_t first_free; /* its number + 1, 0 for none */
} xe_handle_pool;

/* Room for @count more, so that as many puts cannot fail. */
static INLINE bool xe_handle_pool_reserve(xe_handle_pool *pool,
    uint32_t count) {
  xe_handle_pool_entry *entries;
  uint32_t capacity = pool->capacity ? pool->capacity : 16;
  if (count <= pool->capacity - pool->count) return true;
  if (count > XE_HANDLE_POOL_MOST - pool->count) return false;
  while (capacity < pool->count + count) capacity *= 2;
  entries = (xe_handle_pool_entry *)realloc(pool->entries,
      (size_t)capacity * sizeof(*entries));
  if (!entries) return false;
  pool->entries = entries;
  pool->capacity = capacity;
  return true;
}

/* One more, free. False without memory for it: it is still the caller's. */
static INLINE bool xe_handle_pool_put(xe_handle_pool *pool, uint64_t handle) {
  xe_handle_pool_entry *entry;
  if (!xe_handle_pool_reserve(pool, 1)) return false;
  entry = &pool->entries[pool->count++];
  entry->handle = handle;
  entry->taken = 0;
  entry->next_free = pool->first_free;
  pool->first_free = pool->count;
  return true;
}

/* The number of one that is free, the last one given back or put in. */
static INLINE bool xe_handle_pool_take(xe_handle_pool *pool,
    uint32_t *number) {
  xe_handle_pool_entry *entry;
  if (!pool->first_free) return false;
  *number = pool->first_free - 1;
  entry = &pool->entries[*number];
  pool->first_free = entry->next_free;
  entry->taken = 1;
  return true;
}

/* False for one that is not taken, which changes nothing. */
static INLINE bool xe_handle_pool_give_back(xe_handle_pool *pool,
    uint32_t number) {
  xe_handle_pool_entry *entry;
  if (number >= pool->count || !pool->entries[number].taken) return false;
  entry = &pool->entries[number];
  entry->taken = 0;
  entry->next_free = pool->first_free;
  pool->first_free = number + 1;
  return true;
}

/* Of any number below the count. */
static INLINE uint64_t xe_handle_pool_get(const xe_handle_pool *pool,
    uint32_t number) {
  return pool->entries[number].handle;
}

/* Empty, with its memory given back. The handles are the user's to destroy. */
static INLINE void xe_handle_pool_free(xe_handle_pool *pool) {
  free(pool->entries);
  memset(pool, 0, sizeof(*pool));
}

#endif
