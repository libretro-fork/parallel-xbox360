/* What is in a directory, by name, whatever the case of the ASCII letters. Of
 * several with one name, the one that came first is found. The nodes and their
 * names are the user's. No locking. */
#ifndef XE_CORE_NAME_INDEX_H
#define XE_CORE_NAME_INDEX_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#include "libretro/core_guest_path.h"

typedef struct xe_name_node {
  struct xe_name_node *next;
  const char *name; /* may move, but not change while it is in an index */
  size_t length;
  uint32_t hash;
} xe_name_node;

/* Zeroes are an empty one. */
typedef struct xe_name_index {
  xe_name_node **chains;
  xe_name_node *only;   /* the chain of all, as long as they are few */
  uint32_t chain_count; /* a power of two, or 0 */
  uint32_t count;
} xe_name_index;

static INLINE uint32_t xe_name_hash(const char *name, size_t length) {
  uint32_t hash = 2166136261u;
  size_t i;
  for (i = 0; i < length; ++i)
    hash = (hash ^ XE_GUEST_PATH_LOWER((unsigned char)name[i])) * 16777619u;
  return hash ^ (hash >> 15);
}

static INLINE xe_name_node **xe_name_index_chain_(xe_name_index *index,
    uint32_t hash) {
  return index->chain_count
      ? &index->chains[hash & (index->chain_count - 1)] : &index->only;
}

static INLINE void xe_name_index_append_(xe_name_index *index,
    xe_name_node *node) {
  xe_name_node **at = xe_name_index_chain_(index, node->hash);
  while (*at) at = &(*at)->next;
  node->next = NULL;
  *at = node;
}

/* Its name is set. */
static INLINE void xe_name_index_add(xe_name_index *index,
    xe_name_node *node) {
  if (index->count >= (index->chain_count ? index->chain_count : 8) &&
      index->chain_count < 0x40000000u) {
    xe_name_index larger;
    larger.chain_count = index->chain_count ? index->chain_count * 2 : 16;
    larger.count = index->count;
    larger.only = NULL;
    larger.chains = (xe_name_node **)calloc(larger.chain_count,
        sizeof(*larger.chains));
    /* Without it the chains there are only grow longer. */
    if (larger.chains) {
      uint32_t i;
      for (i = 0; i < (index->chain_count ? index->chain_count : 1); ++i) {
        xe_name_node *moved = index->chain_count
            ? index->chains[i] : index->only;
        while (moved) {
          xe_name_node *next = moved->next;
          xe_name_index_append_(&larger, moved);
          moved = next;
        }
      }
      free(index->chains);
      *index = larger;
    }
  }
  node->hash = xe_name_hash(node->name, node->length);
  xe_name_index_append_(index, node);
  ++index->count;
}

/* It has the name yet that it was added with. */
static INLINE void xe_name_index_remove(xe_name_index *index,
    xe_name_node *node) {
  xe_name_node **at = xe_name_index_chain_(index, node->hash);
  while (*at && *at != node) at = &(*at)->next;
  if (!*at) return;
  *at = node->next;
  node->next = NULL;
  --index->count;
}

/* Null if there is none. */
static INLINE xe_name_node *xe_name_index_find(const xe_name_index *index,
    const char *name, size_t length) {
  const uint32_t hash = xe_name_hash(name, length);
  xe_name_node *node = index->chain_count
      ? index->chains[hash & (index->chain_count - 1)] : index->only;
  while (node && (node->hash != hash || node->length != length ||
                  !xe_guest_path_equal_case(node->name, name, length)))
    node = node->next;
  return node;
}

static INLINE void xe_name_index_free(xe_name_index *index) {
  free(index->chains);
  memset(index, 0, sizeof(*index));
}

#endif
