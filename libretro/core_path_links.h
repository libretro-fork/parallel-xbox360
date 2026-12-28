/* Names at the start of a guest's path that stand for another path. Where two
 * of them fit, the longer one does. No locking. */
#ifndef XE_CORE_PATH_LINKS_H
#define XE_CORE_PATH_LINKS_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>

#include "libretro/core_guest_path.h"
#include "libretro/core_utf8.h"

/* A title makes links of its own, and one can lead back to itself. */
#define XE_PATH_LINKS_MOST 32

/* The name follows it, and the target that. */
typedef struct xe_path_link {
  struct xe_path_link *next;
  size_t name_length;
  size_t target_length;
} xe_path_link;

typedef enum xe_path_links_result {
  XE_PATH_LINKS_NONE,     /* no link in it */
  XE_PATH_LINKS_RESOLVED,
  XE_PATH_LINKS_ENDLESS,
  XE_PATH_LINKS_TOO_LONG
} xe_path_links_result;

static INLINE const char *xe_path_link_name(const xe_path_link *link) {
  return (const char *)(link + 1);
}

static INLINE const char *xe_path_link_target(const xe_path_link *link) {
  return (const char *)(link + 1) + link->name_length;
}

/* The one with just that name, or null. */
static INLINE xe_path_link *xe_path_links_find(xe_path_link *links,
    const char *name, size_t length) {
  while (links && (links->name_length != length ||
                   !xe_guest_path_equal_case(xe_path_link_name(links), name,
                       length)))
    links = links->next;
  return links;
}

/* The one a path starts with, or null. */
static INLINE xe_path_link *xe_path_links_match(xe_path_link *links,
    const char *path, size_t length) {
  while (links && (links->name_length > length ||
                   !xe_guest_path_equal_case(xe_path_link_name(links), path,
                       links->name_length)))
    links = links->next;
  return links;
}

/* False for no name, which every path starts with, for one there is, and
 * without memory. */
static INLINE bool xe_path_links_add(xe_path_link **links, const char *name,
    size_t name_length, const char *target, size_t target_length) {
  xe_path_link *link;
  if (!name_length || xe_path_links_find(*links, name, name_length) ||
      target_length > (size_t)-1 - sizeof(*link) - name_length) return false;
  link = (xe_path_link *)malloc(sizeof(*link) + name_length + target_length);
  if (!link) return false;
  link->name_length = name_length;
  link->target_length = target_length;
  memcpy(link + 1, name, name_length);
  if (target_length)
    memcpy((char *)(link + 1) + name_length, target, target_length);
  while (*links && (*links)->name_length >= name_length)
    links = &(*links)->next;
  link->next = *links;
  *links = link;
  return true;
}

/* False if there is none. */
static INLINE bool xe_path_links_remove(xe_path_link **links,
    const char *name, size_t length) {
  xe_path_link *link = xe_path_links_find(*links, name, length);
  if (!link) return false;
  while (*links != link) links = &(*links)->next;
  *links = link->next;
  free(link);
  return true;
}

static INLINE void xe_path_links_free(xe_path_link **links) {
  while (*links) {
    xe_path_link *next = (*links)->next;
    free(*links);
    *links = next;
  }
}

/* Follows them until @path starts with none. Only when one was, @out has it,
 * with one backslash for each run of separators. */
static INLINE xe_path_links_result xe_path_links_resolve(xe_path_link *links,
    const char *path, size_t length, char *out, size_t capacity,
    size_t *out_length) {
  const xe_path_link *link;
  int followed = 0;
  while ((link = xe_path_links_match(links, path, length)) != NULL) {
    const size_t rest = length - link->name_length;
    if (followed++ == XE_PATH_LINKS_MOST) return XE_PATH_LINKS_ENDLESS;
    if (link->target_length > capacity ||
        rest > capacity - link->target_length) return XE_PATH_LINKS_TOO_LONG;
    memmove(out + link->target_length, path + link->name_length, rest);
    if (link->target_length)
      memcpy(out, xe_path_link_target(link), link->target_length);
    length = xe_utf8_fix_separators(out, out, link->target_length + rest,
        '\\');
    path = out;
  }
  *out_length = length;
  return followed ? XE_PATH_LINKS_RESOLVED : XE_PATH_LINKS_NONE;
}

#endif
