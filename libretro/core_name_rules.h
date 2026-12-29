#ifndef XENIA_LIBRETRO_CORE_NAME_RULES_H_
#define XENIA_LIBRETRO_CORE_NAME_RULES_H_

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

/* The few shapes of name and line the core has to recognize, written out
 * as the loops they are. Each was a regular expression, which is a
 * compiler and a matcher to carry and, where one was built per call, the
 * most expensive thing the call did. Nothing here allocates. */

static INLINE int xe_rule_is_space(unsigned char c) {
  return c == ' ' || (unsigned)(c - '\t') < 5u;
}

static INLINE int xe_rule_is_digit(unsigned char c) {
  return (unsigned)(c - '0') < 10u;
}

static INLINE int xe_rule_is_alnum(unsigned char c) {
  return xe_rule_is_digit(c) || (unsigned)((c | 32) - 'a') < 26u;
}

/* A hexadecimal digit; a to f only if @lower. */
static INLINE int xe_rule_is_hex(unsigned char c, int lower) {
  return xe_rule_is_digit(c) || (unsigned)(c - 'A') < 6u ||
         (lower && (unsigned)(c - 'a') < 6u);
}

/* Exactly @digits hexadecimal digits and nothing else: a profile directory
 * is 16 of them in upper case, a plugin directory 8 in either. */
static INLINE int xe_rule_hex_name(const char *name, size_t size,
    size_t digits, int lower) {
  size_t i;
  if (size != digits) return 0;
  for (i = 0; i < size; ++i)
    if (!xe_rule_is_hex((unsigned char)name[i], lower)) return 0;
  return 1;
}

/* A gamertag: 1 to 15 characters, a letter first, then letters and digits
 * in words with one space between them and none at the end. */
static INLINE int xe_rule_gamertag(const char *tag, size_t size) {
  size_t i;
  if (size < 1 || size > 15) return 0;
  if ((unsigned)(((unsigned char)tag[0] | 32) - 'a') >= 26u) return 0;
  for (i = 1; i < size; ++i) {
    if (xe_rule_is_alnum((unsigned char)tag[i])) continue;
    /* A space has a letter or digit on both sides. */
    if (tag[i] != ' ' || i + 1 == size ||
        !xe_rule_is_alnum((unsigned char)tag[i + 1]))
      return 0;
  }
  return 1;
}

/* A patch file: a title id in eight hexadecimal digits, anything on the
 * same line, then ".patch.toml". */
static INLINE int xe_rule_patch_file_name(const char *name, size_t size) {
  static const char suffix[] = ".patch.toml";
  size_t i, suffix_size = sizeof(suffix) - 1;
  if (size < 8 + suffix_size) return 0;
  if (memcmp(name + size - suffix_size, suffix, suffix_size)) return 0;
  for (i = 0; i < 8; ++i)
    if (!xe_rule_is_hex((unsigned char)name[i], 1)) return 0;
  for (; i < size - suffix_size; ++i)
    if (name[i] == '\n' || name[i] == '\r') return 0;
  return 1;
}

#endif
