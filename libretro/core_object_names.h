/* The names kernel objects go by, and a handle for each. Names are the same
 * whatever the case of their ASCII letters. No locking. */
#ifndef XE_CORE_OBJECT_NAMES_H
#define XE_CORE_OBJECT_NAMES_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#include "libretro/core_guest_path.h"

#define XE_OBJECT_NAME_CHAINS 256

typedef struct xe_object_name {
  struct xe_object_name *next;
  uint32_t hash;
  uint32_t handle;
  size_t length; /* of the characters that follow */
} xe_object_name;

/* Zeroes are none. */
typedef struct xe_object_names {
  xe_object_name *chains[XE_OBJECT_NAME_CHAINS];
} xe_object_names;

/* What points to the name, or to the null at the end of where it belongs. */
static INLINE xe_object_name **xe_object_names_at_(xe_object_names *names,
    const char *name, size_t length, uint32_t *hash_out) {
  uint32_t hash = 2166136261u;
  size_t i;
  xe_object_name **at;
  for (i = 0; i < length; ++i) {
    unsigned c = (unsigned char)name[i];
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    hash = (hash ^ c) * 16777619u;
  }
  *hash_out = hash;
  at = &names->chains[(hash ^ (hash >> 16)) % XE_OBJECT_NAME_CHAINS];
  while (*at && ((*at)->hash != hash || (*at)->length != length ||
                 !xe_guest_path_equal_case((const char *)(*at + 1), name,
                     length)))
    at = &(*at)->next;
  return at;
}

/* 0 for a name there is none for. */
static INLINE uint32_t xe_object_names_find(const xe_object_names *names,
    const char *name, size_t length) {
  uint32_t hash;
  xe_object_name *found =
      *xe_object_names_at_((xe_object_names *)names, name, length, &hash);
  return found ? found->handle : 0;
}

/* False if it is taken, or without memory for it. */
static INLINE bool xe_object_names_add(xe_object_names *names,
    const char *name, size_t length, uint32_t handle) {
  uint32_t hash;
  xe_object_name *added;
  xe_object_name **at = xe_object_names_at_(names, name, length, &hash);
  if (*at || length > (size_t)-1 - sizeof(*added)) return false;
  added = (xe_object_name *)malloc(sizeof(*added) + length);
  if (!added) return false;
  added->next = NULL;
  added->hash = hash;
  added->handle = handle;
  added->length = length;
  if (length) memcpy(added + 1, name, length);
  *at = added;
  return true;
}

/* @handle is no more. Its name goes over to @other, one more handle of the
 * same object, or goes with it when that is 0. A name that is another
 * object's stays that one's. */
static INLINE void xe_object_names_close(xe_object_names *names,
    const char *name, size_t length, uint32_t handle, uint32_t other) {
  uint32_t hash;
  xe_object_name **at = xe_object_names_at_(names, name, length, &hash);
  xe_object_name *found = *at;
  if (!found || found->handle != handle) return;
  if (other) {
    found->handle = other;
    return;
  }
  *at = found->next;
  free(found);
}

static INLINE void xe_object_names_free(xe_object_names *names) {
  uint32_t i;
  for (i = 0; i < XE_OBJECT_NAME_CHAINS; ++i) {
    while (names->chains[i]) {
      xe_object_name *next = names->chains[i]->next;
      free(names->chains[i]);
      names->chains[i] = next;
    }
  }
}

#endif
