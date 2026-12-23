#ifndef XENIA_LIBRETRO_CORE_UTF8_H_
#define XENIA_LIBRETRO_CORE_UTF8_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_inline.h>

/* UTF-8 text and paths read where they lie. Nothing here allocates: what
 * is found is an offset and a length into the caller's text, and what is
 * made is written to storage the caller gives, never longer than said.
 *
 * Most of it goes by bytes. In UTF-8 no byte of a longer character is an
 * ASCII one, and a character's bytes are found nowhere but at a character,
 * so separators, ASCII case and whole substrings are the same answer byte
 * by byte as character by character. Text that is not valid UTF-8 is not
 * an error: its stray bytes are bytes to the byte-wise functions, and one
 * U+FFFD each to those that go by characters. */

#define XE_UTF8_NPOS ((size_t)-1)
#define XE_UTF8_REPLACEMENT 0xFFFDu

/* The character at *@pos, which is moved past it. */
static INLINE uint32_t xe_utf8_next(const char *text, size_t size,
    size_t *pos) {
  const unsigned char *s = (const unsigned char *)text + *pos;
  size_t left = size - *pos;
  uint32_t c = s[0];
  if (c < 0x80) { *pos += 1; return c; }
  if (c >= 0xC2 && c <= 0xDF && left >= 2 && (s[1] & 0xC0) == 0x80) {
    *pos += 2;
    return ((c & 0x1F) << 6) | (s[1] & 0x3Fu);
  }
  if (c >= 0xE0 && c <= 0xEF && left >= 3 && (s[1] & 0xC0) == 0x80 &&
      (s[2] & 0xC0) == 0x80) {
    c = ((c & 0x0F) << 12) | ((s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu);
    /* Not the long way round to a short one, and not half a pair. */
    if (c >= 0x800 && (c < 0xD800 || c > 0xDFFF)) { *pos += 3; return c; }
  } else if (c >= 0xF0 && c <= 0xF4 && left >= 4 && (s[1] & 0xC0) == 0x80 &&
      (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
    c = ((c & 0x07) << 18) | ((s[1] & 0x3Fu) << 12) | ((s[2] & 0x3Fu) << 6) |
        (s[3] & 0x3Fu);
    if (c >= 0x10000 && c <= 0x10FFFF) { *pos += 4; return c; }
  }
  *pos += 1;
  return XE_UTF8_REPLACEMENT;
}

/* Writes @c to @out, which has room for four bytes, and returns how many
 * it took. */
static INLINE size_t xe_utf8_put(char *out, uint32_t c) {
  if (c < 0x80) { out[0] = (char)c; return 1; }
  if (c < 0x800) {
    out[0] = (char)(0xC0 | (c >> 6));
    out[1] = (char)(0x80 | (c & 0x3F));
    return 2;
  }
  if (c < 0x10000) {
    out[0] = (char)(0xE0 | (c >> 12));
    out[1] = (char)(0x80 | ((c >> 6) & 0x3F));
    out[2] = (char)(0x80 | (c & 0x3F));
    return 3;
  }
  out[0] = (char)(0xF0 | ((c >> 18) & 0x07));
  out[1] = (char)(0x80 | ((c >> 12) & 0x3F));
  out[2] = (char)(0x80 | ((c >> 6) & 0x3F));
  out[3] = (char)(0x80 | (c & 0x3F));
  return 4;
}

/* How many characters. */
static INLINE size_t xe_utf8_count(const char *text, size_t size) {
  size_t pos = 0, count = 0;
  while (pos < size) { xe_utf8_next(text, size, &pos); ++count; }
  return count;
}

/* Copies @size bytes with the ASCII letters lowered, or raised for
 * @upper. @out may be @text. */
static INLINE void xe_utf8_fold_ascii(char *out, const char *text,
    size_t size, int upper) {
  size_t i;
  for (i = 0; i < size; ++i) {
    unsigned char c = (unsigned char)text[i];
    if (upper) { if ((unsigned)c - 'a' < 26u) c = (unsigned char)(c - 32); }
    else if ((unsigned)c - 'A' < 26u) c = (unsigned char)(c + 32);
    out[i] = (char)c;
  }
}

/* FNV-1a over the characters, four bytes each, low byte first; @fold
 * lowers ASCII letters first. The low bits are what a narrower hash of the
 * same kind gives. */
static INLINE uint64_t xe_utf8_hash_fnv1a(const char *text, size_t size,
    int fold) {
  const uint64_t prime = (((uint64_t)0x00000100) << 32) | 0x000001B3u;
  uint64_t hash = (((uint64_t)0xCBF29CE4u) << 32) | 0x84222325u;
  size_t pos = 0;
  unsigned shift;
  while (pos < size) {
    uint32_t c = xe_utf8_next(text, size, &pos);
    if (fold && c - 'A' < 26u) c += 32;
    for (shift = 0; shift < 32; shift += 8) {
      hash ^= (c >> shift) & 0xFF;
      hash *= prime;
    }
  }
  return hash;
}

/* The offset at or after @from of the first character that is one of
 * @needles', or XE_UTF8_NPOS; *@length is how many bytes it takes. */
static INLINE size_t xe_utf8_find_any(const char *text, size_t size,
    size_t from, const char *needles, size_t needles_size, size_t *length) {
  size_t pos = from;
  while (pos < size) {
    size_t at = pos, n = 0;
    uint32_t c = xe_utf8_next(text, size, &pos);
    while (n < needles_size)
      if (xe_utf8_next(needles, needles_size, &n) == c) {
        *length = pos - at;
        return at;
      }
  }
  *length = 0;
  return XE_UTF8_NPOS;
}

/* Where @needle first occurs whole, or XE_UTF8_NPOS. */
static INLINE size_t xe_utf8_find(const char *text, size_t size,
    const char *needle, size_t needle_size) {
  size_t i;
  if (!needle_size) return 0;
  if (needle_size > size) return XE_UTF8_NPOS;
  for (i = 0; i <= size - needle_size; ++i)
    if (text[i] == needle[0] && !memcmp(text + i, needle, needle_size))
      return i;
  return XE_UTF8_NPOS;
}

/* Equal as far as each one's first NUL, or its end. */
static INLINE int xe_utf8_equal_z(const char *left, size_t left_size,
    const char *right, size_t right_size) {
  size_t i = 0;
  while (i < left_size && left[i] && i < right_size && right[i]) {
    if (left[i] != right[i]) return 0;
    ++i;
  }
  return (i == left_size || !left[i]) && (i == right_size || !right[i]);
}

static INLINE int xe_utf8_starts_with(const char *text, size_t size,
    const char *needle, size_t needle_size) {
  return size >= needle_size && !memcmp(text, needle, needle_size);
}

static INLINE int xe_utf8_ends_with(const char *text, size_t size,
    const char *needle, size_t needle_size) {
  return size >= needle_size &&
         !memcmp(text + size - needle_size, needle, needle_size);
}

/* Paths. @separator is "\\" or "/"; splitting is at either. */

/* Either separator becomes @separator and a run of them one; @out holds
 * @size bytes. Returns the length written. */
static INLINE size_t xe_utf8_fix_separators(char *out, const char *path,
    size_t size, char separator) {
  size_t i, length = 0;
  for (i = 0; i < size; ++i) {
    char c = path[i];
    if (c == '\\' || c == '/') {
      if (!length || out[length - 1] != separator) out[length++] = separator;
    } else {
      out[length++] = c;
    }
  }
  return length;
}

/* The last component, trailing separators aside: its offset, with its
 * length in *@length (0 for a path of nothing but separators). */
static INLINE size_t xe_utf8_path_name(const char *path, size_t size,
    char separator, size_t *length) {
  size_t end = size, start;
  while (end && path[end - 1] == separator) --end;
  start = end;
  while (start && path[start - 1] != separator) --start;
  *length = end - start;
  return start;
}

/* How much of a name is in front of its last dot. A dot that begins the
 * name is part of it. */
static INLINE size_t xe_utf8_name_base(const char *name, size_t size) {
  size_t i = size;
  while (i > 1) {
    --i;
    if (name[i] == '.') return i;
  }
  return size;
}

/* How much of a path is in front of its last component and the separators
 * before that: 0 when there is nothing there. */
static INLINE size_t xe_utf8_path_base(const char *path, size_t size,
    char separator) {
  size_t end = size;
  while (end && path[end - 1] == separator) --end;
  while (end && path[end - 1] != separator) --end;
  while (end && path[end - 1] == separator) --end;
  return end;
}

/* @path without "." components and with ".." taking the one before it,
 * unless that is a device ("game:") or there is none; components joined
 * by @separator, with one in front if @path began with it. @out holds
 * @size bytes. Returns the length written. */
static INLINE size_t xe_utf8_canonicalize(char *out, const char *path,
    size_t size, char separator) {
  size_t root, length, pos = 0;
  if (!size) return 0;
  root = path[0] == separator ? 1 : 0;
  if (root) out[0] = separator;
  length = root;
  for (;;) {
    size_t start, part;
    while (pos < size && (path[pos] == '\\' || path[pos] == '/')) ++pos;
    if (pos == size) break;
    start = pos;
    while (pos < size && path[pos] != '\\' && path[pos] != '/') ++pos;
    part = pos - start;
    if (part == 1 && path[start] == '.') continue;
    if (part == 2 && path[start] == '.' && path[start + 1] == '.') {
      /* What is written holds no separator but the ones put between
       * components, so the last one is where the last component starts. */
      if (length > root && out[length - 1] != ':') {
        while (length > root && out[length - 1] != separator) --length;
        if (length > root) --length;
      }
      continue;
    }
    if (length > root) out[length++] = separator;
    memmove(out + length, path + start, part);
    length += part;
  }
  return length;
}

/* UTF-16 in host byte order, read and written a byte at a time so the
 * text may be of any 16-bit type and lie at any address. A surrogate
 * without its other half, like any byte that is not UTF-8, comes out as
 * U+FFFD. */

static INLINE uint32_t xe_utf16_unit(const void *text, size_t index) {
  uint16_t unit;
  memcpy(&unit, (const char *)text + index * 2, 2);
  return unit;
}

/* Writes @units of UTF-16 as UTF-8, up to @capacity bytes, and returns the
 * length the whole text takes: call with no capacity for the size. */
static INLINE size_t xe_utf8_from_utf16(char *out, size_t capacity,
    const void *text, size_t units) {
  size_t i = 0, length = 0;
  while (i < units) {
    uint32_t c = xe_utf16_unit(text, i++);
    char bytes[4];
    size_t n;
    if (c >= 0xD800 && c <= 0xDBFF && i < units &&
        (xe_utf16_unit(text, i) & 0xFC00) == 0xDC00)
      c = 0x10000 + ((c - 0xD800) << 10) + (xe_utf16_unit(text, i++) - 0xDC00);
    else if (c >= 0xD800 && c <= 0xDFFF)
      c = XE_UTF8_REPLACEMENT;
    n = xe_utf8_put(bytes, c);
    if (length + n <= capacity) memcpy(out + length, bytes, n);
    length += n;
  }
  return length;
}

/* The same the other way: UTF-16 units written and counted. */
static INLINE size_t xe_utf8_to_utf16(void *out, size_t capacity,
    const char *text, size_t size) {
  size_t pos = 0, length = 0;
  while (pos < size) {
    uint32_t c = xe_utf8_next(text, size, &pos);
    uint16_t pair[2];
    size_t n = 1;
    pair[0] = (uint16_t)c;
    if (c >= 0x10000) {
      pair[0] = (uint16_t)(0xD800 + ((c - 0x10000) >> 10));
      pair[1] = (uint16_t)(0xDC00 + ((c - 0x10000) & 0x3FF));
      n = 2;
    }
    if (length + n <= capacity) memcpy((char *)out + length * 2, pair, n * 2);
    length += n;
  }
  return length;
}

#endif
