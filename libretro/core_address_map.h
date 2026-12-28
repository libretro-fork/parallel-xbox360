/* A pointer for each of any number of addresses, in one array that is at most
 * half full. No locking. */
#ifndef XE_CORE_ADDRESS_MAP_H
#define XE_CORE_ADDRESS_MAP_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

typedef struct xe_address_pair {
  void *item; /* null where there is none */
  uint32_t address;
} xe_address_pair;

/* Zeroes are an empty one. */
typedef struct xe_address_map {
  xe_address_pair *pairs;
  uint32_t capacity; /* a power of two, or 0 */
  uint32_t count;
} xe_address_map;

static INLINE uint32_t xe_address_map_home_(const xe_address_map *map,
    uint32_t address) {
  address = (address ^ (address >> 2)) * 0x9E3779B1u;
  return (address ^ (address >> 15)) & (map->capacity - 1);
}

static INLINE uint32_t xe_address_map_at_(const xe_address_map *map,
    uint32_t address) {
  uint32_t at = xe_address_map_home_(map, address);
  while (map->pairs[at].item && map->pairs[at].address != address)
    at = (at + 1) & (map->capacity - 1);
  return at;
}

/* Null if there is none. */
static INLINE void *xe_address_map_find(const xe_address_map *map,
    uint32_t address) {
  return map->capacity
      ? map->pairs[xe_address_map_at_(map, address)].item : NULL;
}

/* @item is not null and takes the place of one that was there. False without
 * memory for it. */
static INLINE bool xe_address_map_set(xe_address_map *map, uint32_t address,
    void *item) {
  xe_address_pair *pair;
  if (map->count >= map->capacity / 2) {
    xe_address_map larger;
    uint32_t i;
    if (map->capacity >= 0x80000000u) return false;
    larger.capacity = map->capacity ? map->capacity * 2 : 256;
    larger.count = map->count;
    larger.pairs =
        (xe_address_pair *)calloc(larger.capacity, sizeof(*larger.pairs));
    if (!larger.pairs) return false;
    for (i = 0; i < map->capacity; ++i)
      if (map->pairs[i].item)
        larger.pairs[xe_address_map_at_(&larger, map->pairs[i].address)] =
            map->pairs[i];
    free(map->pairs);
    *map = larger;
  }
  pair = &map->pairs[xe_address_map_at_(map, address)];
  if (!pair->item) ++map->count;
  pair->item = item;
  pair->address = address;
  return true;
}

static INLINE void xe_address_map_remove(xe_address_map *map,
    uint32_t address) {
  const uint32_t mask = map->capacity - 1;
  uint32_t hole, at;
  if (!map->capacity) return;
  hole = xe_address_map_at_(map, address);
  if (!map->pairs[hole].item) return;
  --map->count;
  /* Those that are further from their homes for it move up. */
  for (at = (hole + 1) & mask; map->pairs[at].item; at = (at + 1) & mask) {
    const uint32_t home = xe_address_map_home_(map, map->pairs[at].address);
    if (((at - home) & mask) >= ((at - hole) & mask)) {
      map->pairs[hole] = map->pairs[at];
      hole = at;
    }
  }
  map->pairs[hole].item = NULL;
}

/* In no order, from a @cursor of 0 to null, as long as none is set or
 * removed. */
static INLINE const xe_address_pair *xe_address_map_next(
    const xe_address_map *map, uint32_t *cursor) {
  while (*cursor < map->capacity) {
    const xe_address_pair *pair = &map->pairs[(*cursor)++];
    if (pair->item) return pair;
  }
  return NULL;
}

static INLINE void xe_address_map_free(xe_address_map *map) {
  free(map->pairs);
  memset(map, 0, sizeof(*map));
}

#endif
