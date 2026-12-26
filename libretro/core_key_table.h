/* What a renderer has made, by the key it was made for: a hash table for keys
 * of up to 16 words. One thread uses a table. An entry stays where it is until
 * it is removed, so its value can be pointed to; memory is taken 64 entries at
 * a time, and none for a key that comes back after others were removed. */
#ifndef XE_CORE_KEY_TABLE_H
#define XE_CORE_KEY_TABLE_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_KEY_BLOCK 64
#define XE_KEY_BLOCKS 1024
#define XE_KEY_WORDS 16

/* In front of the key and the value. */
typedef struct xe_key_entry {
  uint32_t hash;
  uint32_t number; /* + 1; of the next free one for one that is not there */
  uint32_t there;
  uint32_t unused;
} xe_key_entry;

typedef struct xe_key_table {
  uint32_t key_size, value_at, stride; /* in bytes */
  uint32_t count;
  uint32_t used; /* entries that were ever given out */
  uint32_t free_entry; /* + 1 */
  uint32_t place_count; /* a power of two, or none yet */
  uint32_t *places; /* number + 1 by hash, 0 for none */
  unsigned char *blocks[XE_KEY_BLOCKS];
} xe_key_table;

/* Sizes in bytes, of a key at most XE_KEY_WORDS * 4. Takes no memory yet. */
static INLINE void xe_key_table_init(xe_key_table *t, uint32_t key_size,
    uint32_t value_size) {
  memset(t, 0, sizeof(*t));
  t->key_size = key_size;
  t->value_at = (uint32_t)sizeof(xe_key_entry) + ((t->key_size + 7) & ~7u);
  t->stride = (t->value_at + value_size + 7) & ~7u;
}

static INLINE uint32_t xe_key_hash(const uint32_t *words, uint32_t count) {
  uint32_t hash = 0x9E3779B9u, i;
  for (i = 0; i < count; ++i) {
    hash ^= words[i];
    hash *= 0x85EBCA6Bu;
    hash ^= hash >> 15;
  }
  hash *= 0xC2B2AE35u;
  return hash ^ (hash >> 16);
}

static INLINE xe_key_entry *xe_key_entry_at(const xe_key_table *t,
    uint32_t number) {
  --number;
  return (xe_key_entry *)(void *)(t->blocks[number / XE_KEY_BLOCK] +
      (size_t)(number % XE_KEY_BLOCK) * t->stride);
}

static INLINE void *xe_key_entry_value(const xe_key_table *t,
    xe_key_entry *entry) {
  return (unsigned char *)entry + t->value_at;
}

/* The key of a value that is there. */
static INLINE const void *xe_key_of(const xe_key_table *t, const void *value) {
  return (const unsigned char *)value - t->value_at + sizeof(xe_key_entry);
}

/* The value, or null. */
static INLINE void *xe_key_find(const xe_key_table *t, const void *key) {
  uint32_t words[XE_KEY_WORDS], hash, place, number;
  if (!t->count) return NULL;
  words[(t->key_size - 1) / 4] = 0;
  memcpy(words, key, t->key_size);
  hash = xe_key_hash(words, (t->key_size + 3) / 4);
  place = hash & (t->place_count - 1);
  while ((number = t->places[place]) != 0) {
    xe_key_entry *entry = xe_key_entry_at(t, number);
    if (entry->hash == hash && !memcmp(entry + 1, words, t->key_size))
      return xe_key_entry_value(t, entry);
    place = (place + 1) & (t->place_count - 1);
  }
  return NULL;
}

/* So that the next add cannot fail. */
static INLINE bool xe_key_table_reserve(xe_key_table *t) {
  if (!t->free_entry && !(t->used % XE_KEY_BLOCK) &&
      (t->used == XE_KEY_BLOCK * XE_KEY_BLOCKS ||
       !t->blocks[t->used / XE_KEY_BLOCK])) {
    if (t->used == XE_KEY_BLOCK * XE_KEY_BLOCKS) return false;
    t->blocks[t->used / XE_KEY_BLOCK] =
        (unsigned char *)malloc((size_t)XE_KEY_BLOCK * t->stride);
    if (!t->blocks[t->used / XE_KEY_BLOCK]) return false;
  }
  if ((t->count + 1) * 2 > t->place_count) {
    const uint32_t place_count = t->place_count ? t->place_count * 2 : 64;
    uint32_t *places = (uint32_t *)calloc(place_count, sizeof(*places));
    uint32_t i;
    if (!places) return false;
    for (i = 0; i < t->place_count; ++i) {
      uint32_t place;
      if (!t->places[i]) continue;
      place = xe_key_entry_at(t, t->places[i])->hash & (place_count - 1);
      while (places[place]) place = (place + 1) & (place_count - 1);
      places[place] = t->places[i];
    }
    free(t->places);
    t->places = places;
    t->place_count = place_count;
  }
  return true;
}

/* For a key that is not there. Its value, all zeroes, or null without memory. */
static INLINE void *xe_key_add(xe_key_table *t, const void *key) {
  xe_key_entry *entry;
  uint32_t words[XE_KEY_WORDS], number, place;
  if (!xe_key_table_reserve(t)) return NULL;
  number = t->free_entry;
  if (number) t->free_entry = xe_key_entry_at(t, number)->number;
  else number = ++t->used;
  words[(t->key_size - 1) / 4] = 0;
  memcpy(words, key, t->key_size);
  entry = xe_key_entry_at(t, number);
  entry->hash = xe_key_hash(words, (t->key_size + 3) / 4);
  entry->number = number;
  entry->there = 1;
  entry->unused = 0;
  memcpy(entry + 1, words, t->key_size);
  memset(xe_key_entry_value(t, entry), 0, t->stride - t->value_at);
  place = entry->hash & (t->place_count - 1);
  while (t->places[place]) place = (place + 1) & (t->place_count - 1);
  t->places[place] = number;
  ++t->count;
  return xe_key_entry_value(t, entry);
}

/* A value that is there. */
static INLINE void xe_key_remove(xe_key_table *t, void *value) {
  xe_key_entry *entry =
      (xe_key_entry *)(void *)((unsigned char *)value - t->value_at);
  const uint32_t mask = t->place_count - 1, number = entry->number;
  uint32_t hole = entry->hash & mask, place;
  while (t->places[hole] != number) hole = (hole + 1) & mask;
  /* Those behind it move up unless that is before where they are looked for. */
  for (place = (hole + 1) & mask; t->places[place];
      place = (place + 1) & mask) {
    const uint32_t wanted = xe_key_entry_at(t, t->places[place])->hash & mask;
    if (((place - wanted) & mask) < ((place - hole) & mask)) continue;
    t->places[hole] = t->places[place];
    hole = place;
  }
  t->places[hole] = 0;
  entry->there = 0;
  entry->number = t->free_entry;
  t->free_entry = number;
  --t->count;
}

/* The next value there is, from a cursor that starts at 0, or null after the
 * last. The one it gave may be removed before it is asked again. */
static INLINE void *xe_key_next(const xe_key_table *t, uint32_t *cursor) {
  while (*cursor < t->used) {
    xe_key_entry *entry = xe_key_entry_at(t, ++*cursor);
    if (entry->there) return xe_key_entry_value(t, entry);
  }
  return NULL;
}

/* Empty, with its memory given back. */
static INLINE void xe_key_table_free(xe_key_table *t) {
  uint32_t i;
  for (i = 0; i < XE_KEY_BLOCKS && t->blocks[i]; ++i) {
    free(t->blocks[i]);
    t->blocks[i] = NULL;
  }
  free(t->places);
  t->places = NULL;
  t->place_count = 0;
  t->count = 0;
  t->used = 0;
  t->free_entry = 0;
}

#endif
