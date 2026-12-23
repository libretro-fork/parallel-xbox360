#ifndef XENIA_LIBRETRO_CORE_WILDCARD_H_
#define XENIA_LIBRETRO_CORE_WILDCARD_H_

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

/* The file name patterns of directory queries: literal text, "?" for any
 * one character and "*" for any run, matched without regard to the case of
 * ASCII letters. The pattern is kept in the structure and a name is matched
 * where it lies: nothing is allocated for either.
 *
 * The matching is what the guest-facing code has always done, which is not
 * quite a glob: text after a "*" is looked for at its first occurrence, and
 * a pattern that ends in "?" or "*" accepts a longer name. */

/* Longer than any name a directory holds. */
#define XE_WILDCARD_PATTERN_MAX 255

typedef struct xe_wildcard {
  unsigned short size;                        /* of the pattern, in bytes */
  unsigned char valid;                        /* 0: matches nothing */
  char pattern[XE_WILDCARD_PATTERN_MAX + 1];  /* ASCII letters lowered */
} xe_wildcard;

#define XE_WILDCARD_LOWER(c) \
  ((char)((unsigned)((unsigned char)(c)) - 'A' < 26u ? (c) + 32 : (c)))

/* Takes @pattern. One too long to keep matches nothing, and 0 is
 * returned. */
static INLINE int xe_wildcard_set(xe_wildcard *wildcard, const char *pattern,
    size_t size) {
  size_t i;
  wildcard->size = 0;
  wildcard->valid = 0;
  if (size > XE_WILDCARD_PATTERN_MAX) return 0;
  for (i = 0; i < size; ++i)
    wildcard->pattern[i] = XE_WILDCARD_LOWER(pattern[i]);
  wildcard->pattern[size] = '\0';
  wildcard->size = (unsigned short)size;
  wildcard->valid = 1;
  return 1;
}

/* Where @text, already lowered, first occurs in @name at or after @offset,
 * or (size_t)-1. */
static INLINE size_t xe_wildcard_find(const char *name, size_t size,
    size_t offset, const char *text, size_t length) {
  size_t i, j;
  if (length > size) return (size_t)-1;
  for (i = offset; i <= size - length; ++i) {
    for (j = 0; j < length; ++j)
      if (XE_WILDCARD_LOWER(name[i + j]) != text[j]) break;
    if (j == length) return i;
  }
  return (size_t)-1;
}

/* Literal text of the pattern against @name from *@offset on. @from_start:
 * it has to be right there; @to_end: it has to end the name. */
static INLINE int xe_wildcard_text(const char *name, size_t size,
    size_t *offset, const char *text, size_t length, int from_start,
    int to_end) {
  size_t found;
  if (size - *offset < length) return 0;
  found = xe_wildcard_find(name, size, *offset, text, length);
  if (found == (size_t)-1) return 0;
  if (from_start && found != *offset) return 0;
  if (to_end && found != size - length) return 0;
  *offset = found + length;
  return 1;
}

static INLINE int xe_wildcard_match(const xe_wildcard *wildcard,
    const char *name, size_t size) {
  const char *pattern = wildcard->pattern;
  size_t pattern_size = wildcard->size;
  size_t last = 0, offset = 0, n;
  /* Text before the first wildcard starts the name. */
  int from_start = 1;
  if (!wildcard->valid) return 0;
  for (;;) {
    for (n = last; n < pattern_size; ++n)
      if (pattern[n] == '*' || pattern[n] == '?') break;
    if (n == pattern_size) break;
    if (last != n &&
        !xe_wildcard_text(name, size, &offset, pattern + last, n - last,
            from_start, 0))
      return 0;
    if (pattern[n] == '?') {
      /* A run of them is that many characters, whatever they are. */
      size_t count = 1;
      while (n + count < pattern_size && pattern[n + count] == '?') ++count;
      if (size - offset < count) return 0;
      offset += count;
      last = n + count;
    } else {
      last = n + 1;
    }
    from_start = 0;
  }
  /* Text after the last wildcard ends the name; with no wildcard at all it
   * is the name. */
  if (last != pattern_size &&
      !xe_wildcard_text(name, size, &offset, pattern + last,
          pattern_size - last, last == 0, 1))
    return 0;
  return 1;
}

#endif
