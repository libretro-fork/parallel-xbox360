/* Names that are wanted, of which some are there: a driver's extensions. The
 * names are borrowed, and have to stay. */
#ifndef XE_CORE_WANTED_NAMES_H
#define XE_CORE_WANTED_NAMES_H

#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_WANTED_NAMES_MOST 64

/* Zeroes are an empty one. */
typedef struct xe_wanted_names {
  uint32_t wanted_count;
  uint32_t taken_count;
  bool full; /* one was left out */
  struct {
    const char *name;
    bool *there;
  } wanted[XE_WANTED_NAMES_MOST];
  /* Those to ask the driver for, in the order they were found. */
  const char *taken[XE_WANTED_NAMES_MOST];
} xe_wanted_names;

/* @there is set once the name is found. The first of a name is kept. */
static INLINE void xe_wanted_add(xe_wanted_names *names, const char *name,
    bool *there) {
  uint32_t i;
  for (i = 0; i < names->wanted_count; ++i)
    if (!strcmp(names->wanted[i].name, name)) return;
  if (names->wanted_count == XE_WANTED_NAMES_MOST) {
    names->full = true;
    return;
  }
  names->wanted[names->wanted_count].name = name;
  names->wanted[names->wanted_count++].there = there;
}

static INLINE bool xe_wanted_is_taken(const xe_wanted_names *names,
    const char *name) {
  uint32_t i;
  for (i = 0; i < names->taken_count; ++i)
    if (!strcmp(names->taken[i], name)) return true;
  return false;
}

/* One that is needed whatever it is for. False if there is no room. */
static INLINE bool xe_wanted_take(xe_wanted_names *names, const char *name) {
  if (xe_wanted_is_taken(names, name)) return true;
  if (names->taken_count == XE_WANTED_NAMES_MOST) return false;
  names->taken[names->taken_count++] = name;
  return true;
}

/* The driver has this one. @name may go afterwards. */
static INLINE void xe_wanted_found(xe_wanted_names *names, const char *name) {
  uint32_t i;
  for (i = 0; i < names->wanted_count; ++i) {
    if (strcmp(names->wanted[i].name, name)) continue;
    if (!*names->wanted[i].there && xe_wanted_take(names, names->wanted[i].name))
      *names->wanted[i].there = true;
    return;
  }
}

#endif
