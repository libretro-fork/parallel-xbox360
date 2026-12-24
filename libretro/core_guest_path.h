#ifndef XENIA_LIBRETRO_CORE_GUEST_PATH_H_
#define XENIA_LIBRETRO_CORE_GUEST_PATH_H_

#include <stddef.h>

#include <retro_inline.h>

/* Guest paths as bytes, read where they lie. They are UTF-8, in which no
 * byte of a longer character is a separator, a dot or a letter of ASCII, so
 * all of this is the same answer as going character by character. */

#define XE_GUEST_PATH_LOWER(c) \
  ((unsigned char)((unsigned)(c) - 'A' < 26u ? (c) + 32 : (c)))

/* @size bytes equal, but for the case of the letters A to Z. */
static INLINE int xe_guest_path_equal_case(const char *left, const char *right,
    size_t size) {
  size_t i;
  for (i = 0; i < size; ++i) {
    unsigned char l = (unsigned char)left[i], r = (unsigned char)right[i];
    if (l != r && XE_GUEST_PATH_LOWER(l) != XE_GUEST_PATH_LOWER(r)) return 0;
  }
  return 1;
}

/* The next component of @path from *@cursor on, whichever of the two
 * separators divide it: its start, with its length in *@length, or NULL at
 * the end. Empty components are passed over. */
static INLINE const char *xe_guest_path_next(const char *path, size_t size,
    size_t *cursor, size_t *length) {
  size_t i = *cursor, start;
  while (i < size && (path[i] == '\\' || path[i] == '/')) ++i;
  if (i >= size) { *cursor = size; *length = 0; return NULL; }
  start = i;
  while (i < size && path[i] != '\\' && path[i] != '/') ++i;
  *cursor = i;
  *length = i - start;
  return path + start;
}

/* A name an entry can have: one component, and not the directory itself or
 * the one above. */
static INLINE int xe_guest_path_is_name(const char *name, size_t size) {
  size_t i;
  if (!size || (name[0] == '.' && (size == 1 || (size == 2 && name[1] == '.'))))
    return 0;
  for (i = 0; i < size; ++i)
    if (!name[i] || name[i] == '\\' || name[i] == '/' || name[i] == ':')
      return 0;
  return 1;
}

/* Nothing for canonicalizing to change: backslashes only, one at a time and
 * none at the end, and no "." or ".." component. */
static INLINE int xe_guest_path_is_canonical(const char *path, size_t size) {
  size_t i, start = 0;
  if (!size) return 1;
  if (path[size - 1] == '\\') return 0;
  for (i = 0; i <= size; ++i) {
    if (i < size && path[i] == '/') return 0;
    if (i == size || path[i] == '\\') {
      size_t length = i - start;
      if (!length && i) return 0;
      if (length == 1 && path[start] == '.') return 0;
      if (length == 2 && path[start] == '.' && path[start + 1] == '.') return 0;
      start = i + 1;
    }
  }
  return 1;
}

#endif
