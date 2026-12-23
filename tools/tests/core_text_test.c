/* The C89 modules under xe::utf8, xe::to_utf16 and xe::StringBuffer:
 * libretro/core_utf8.h and core_string_buffer.h, with libretro-common's
 * <encodings/utf.h> for what the core takes from there. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int refuse;
static unsigned long first_blocks;
static void *test_allocate(size_t size) {
  if (refuse) return NULL;
  ++first_blocks;
  return malloc(size);
}
static void *test_reallocate(void *block, size_t size) {
  return refuse ? NULL : realloc(block, size);
}
#define XE_STRING_BUFFER_ALLOCATE test_allocate
#define XE_STRING_BUFFER_REALLOCATE test_reallocate

#include <encodings/utf.h>

#include "libretro/core_string_buffer.h"
#include "libretro/core_utf8.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

#define S(text) text, sizeof(text) - 1

static void test_characters(void) {
  /* Every character libretro-common writes is read back as itself, from
   * as many bytes as its range takes. */
  uint32_t c;
  char bytes[8];
  size_t pos, n;
  unsigned i;
  static const struct { const char *text; size_t size; } bad[] = {
    {"\x80", 1},             /* a continuation alone */
    {"\xC0\x80", 2},         /* two bytes for what takes one */
    {"\xC1\xBF", 2},
    {"\xE0\x80\x80", 3},     /* three for what takes two */
    {"\xED\xA0\x80", 3},     /* half a surrogate pair */
    {"\xF0\x80\x80\x80", 4}, /* four for what takes three */
    {"\xF4\x90\x80\x80", 4}, /* past the last character */
    {"\xF8\x88\x80\x80", 4},
    {"\xE4\xB8", 2},         /* cut short */
    {"\xF0\x9F\x98", 3},
    {"\xFF", 1}
  };
  for (c = 0; c <= 0x10FFFF; ++c) {
    if (c >= 0xD800 && c <= 0xDFFF) continue;
    n = utf8_put(bytes, c);
    pos = 0;
    if (n != (size_t)(c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4) ||
        xe_utf8_next(bytes, n, &pos) != c || pos != n) {
      printf("FAIL: round trip of U+%04lX\n", (unsigned long)c);
      ++failures;
      break;
    }
  }
  /* What is not UTF-8 is one U+FFFD a byte, and reading never passes the
   * end. */
  for (i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    pos = 0;
    CHECK(xe_utf8_next(bad[i].text, bad[i].size, &pos) == XE_UTF8_REPLACEMENT);
    CHECK(pos == 1);
    CHECK(xe_utf8_count(bad[i].text, bad[i].size) <= bad[i].size);
  }
  CHECK(xe_utf8_count(S("")) == 0);
  CHECK(xe_utf8_count(S("a\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80")) == 4);
}

static uint64_t reference_hash(const uint32_t *text, size_t count) {
  uint64_t hash = (((uint64_t)0xCBF29CE4u) << 32) | 0x84222325u;
  size_t i;
  unsigned b;
  for (i = 0; i < count; ++i)
    for (b = 0; b < 4; ++b) {
      hash ^= (text[i] >> (b * 8)) & 0xFF;
      hash *= (((uint64_t)0x100) << 32) | 0x1B3u;
    }
  return hash;
}

static void test_text(void) {
  static const uint32_t mixed[] = {'A', 0xE9, 'z', 0x1F600};
  static const uint32_t lowered[] = {'a', 0xE9, 'z', 0x1F600};
  char out[32];
  size_t length;
  CHECK(xe_utf8_hash_fnv1a(S("A\xC3\xA9z\xF0\x9F\x98\x80"), 0) ==
        reference_hash(mixed, 4));
  CHECK(xe_utf8_hash_fnv1a(S("A\xC3\xA9z\xF0\x9F\x98\x80"), 1) ==
        reference_hash(lowered, 4));
  CHECK(xe_utf8_hash_fnv1a(S(""), 0) == reference_hash(mixed, 0));

  xe_utf8_fold_ascii(out, S("aZ@[`{\xC3\x89"), 0);
  CHECK(!memcmp(out, "az@[`{\xC3\x89", 8));
  xe_utf8_fold_ascii(out, S("aZ@[`{\xC3\x89"), 1);
  CHECK(!memcmp(out, "AZ@[`{\xC3\x89", 8));

  /* A needle is a character, not its bytes: the second byte of one is not
   * found inside another. */
  CHECK(xe_utf8_find_any(S("ab\\c/d"), 0, S("\\/"), &length) == 2 &&
        length == 1);
  CHECK(xe_utf8_find_any(S("ab\\c/d"), 3, S("\\/"), &length) == 4);
  CHECK(xe_utf8_find_any(S("abc"), 0, S("\\/"), &length) == XE_UTF8_NPOS);
  CHECK(xe_utf8_find_any(S("x\xC3\xA9y\xE4\xB8\xAD"), 0, S("\xE4\xB8\xAD"),
                         &length) == 4 && length == 3);
  CHECK(xe_utf8_find_any(S("\xC4\xA9"), 0, S("\xC3\xA9"), &length) ==
        XE_UTF8_NPOS);
  CHECK(xe_utf8_find_any(S(""), 0, S("a"), &length) == XE_UTF8_NPOS);

  CHECK(xe_utf8_find(S("hello"), S("")) == 0);
  CHECK(xe_utf8_find(S("hello"), S("llo")) == 2);
  CHECK(xe_utf8_find(S("hello"), S("lloo")) == XE_UTF8_NPOS);
  CHECK(xe_utf8_find(S("he"), S("hello")) == XE_UTF8_NPOS);
  CHECK(xe_utf8_find(S("aab"), S("ab")) == 1);

  CHECK(xe_utf8_equal_z(S("abc\0x"), S("abc")));
  CHECK(xe_utf8_equal_z(S("abc\0x"), S("abc\0y")));
  CHECK(!xe_utf8_equal_z(S("abc"), S("abd")));
  CHECK(!xe_utf8_equal_z(S("abc"), S("ab")));
  CHECK(xe_utf8_equal_z(S(""), S("\0q")));

  /* White space off the ends that are asked for, and none from inside. */
  CHECK(xe_utf8_trim(S(" \t\r\n\v\f a b \n"), 1, 1, &length) == 7 &&
        length == 3);
  CHECK(xe_utf8_trim(S("  a b  "), 1, 0, &length) == 2 && length == 5);
  CHECK(xe_utf8_trim(S("  a b  "), 0, 1, &length) == 0 && length == 5);
  CHECK(xe_utf8_trim(S("  a b  "), 0, 0, &length) == 0 && length == 7);
  CHECK(xe_utf8_trim(S("   "), 1, 1, &length) == 3 && length == 0);
  CHECK(xe_utf8_trim(S("   "), 0, 1, &length) == 0 && length == 0);
  CHECK(xe_utf8_trim(S(""), 1, 1, &length) == 0 && length == 0);
  /* Only those six: not a NUL, a backspace or a byte of a longer
   * character. */
  CHECK(xe_utf8_trim(S("\0a\b"), 1, 1, &length) == 0 && length == 3);
  CHECK(xe_utf8_trim(S("\xC2\xA0x\xC2\x85"), 1, 1, &length) == 0 &&
        length == 5);

  /* Lines: split at each newline, with what is after the last one, and
   * nothing after a final newline. */
  {
    static const char lines[] = "one\r\n\ntwo\rx\nlast";
    size_t pos = 0;
    const char *line;
    line = xe_utf8_next_line(S(lines), &pos, &length, 1);
    CHECK(line == lines && length == 3 && pos == 5);
    line = xe_utf8_next_line(S(lines), &pos, &length, 1);
    CHECK(line == lines + 5 && length == 0 && pos == 6);
    line = xe_utf8_next_line(S(lines), &pos, &length, 1);
    CHECK(line == lines + 6 && length == 5 && pos == 12);
    line = xe_utf8_next_line(S(lines), &pos, &length, 1);
    CHECK(line == lines + 12 && length == 4 && pos == 16);
    CHECK(!xe_utf8_next_line(S(lines), &pos, &length, 1));
    /* The return is the line's own unless asked off. */
    pos = 0;
    line = xe_utf8_next_line(S(lines), &pos, &length, 0);
    CHECK(line == lines && length == 4 && pos == 5);
    pos = 0;
    CHECK(xe_utf8_next_line(S("a\n"), &pos, &length, 1) && length == 1);
    CHECK(!xe_utf8_next_line(S("a\n"), &pos, &length, 1));
    pos = 0;
    CHECK(xe_utf8_next_line(S("\n"), &pos, &length, 1) && length == 0);
    CHECK(!xe_utf8_next_line(S("\n"), &pos, &length, 1));
    pos = 0;
    CHECK(!xe_utf8_next_line(S(""), &pos, &length, 1));
  }

  CHECK(xe_utf8_starts_with(S("game:\\x"), S("game:")));
  CHECK(!xe_utf8_starts_with(S("gam"), S("game:")));
  CHECK(xe_utf8_starts_with(S("x"), S("")));
  CHECK(xe_utf8_ends_with(S("12h"), S("h")));
  CHECK(!xe_utf8_ends_with(S("h"), S("12h")));
  CHECK(xe_utf8_ends_with(S(""), S("")));
}

static int fixed(const char *path, char separator, const char *want) {
  char out[64];
  size_t n = xe_utf8_fix_separators(out, path, strlen(path), separator);
  return n == strlen(want) && !memcmp(out, want, n);
}

static int named(const char *path, const char *want, const char *want_base) {
  size_t length, offset = xe_utf8_path_name(path, strlen(path), '\\', &length);
  size_t base = xe_utf8_name_base(path + offset, length);
  return length == strlen(want) && !memcmp(path + offset, want, length) &&
         base == strlen(want_base) && !memcmp(path + offset, want_base, base);
}

static int based(const char *path, const char *want) {
  size_t n = xe_utf8_path_base(path, strlen(path), '\\');
  return n == strlen(want) && !memcmp(path, want, n);
}

static int canonical(const char *path, char separator, const char *want) {
  char out[64], same[64];
  size_t size = strlen(path), n, m;
  n = xe_utf8_canonicalize(out, path, size, separator);
  /* And where it lies: the result is never longer than the path. */
  memcpy(same, path, size);
  m = xe_utf8_canonicalize(same, same, size, separator);
  return n <= size && n == strlen(want) && !memcmp(out, want, n) && m == n &&
         !memcmp(same, want, n);
}

static void test_paths(void) {
  CHECK(fixed("a/b\\c", '\\', "a\\b\\c"));
  CHECK(fixed("a//\\b\\/", '/', "a/b/"));
  CHECK(fixed("", '\\', ""));
  CHECK(fixed("\\\\x", '\\', "\\x"));

  CHECK(named("a\\b\\file.tar.gz", "file.tar.gz", "file.tar"));
  CHECK(named("a\\b\\", "b", "b"));
  CHECK(named("\\\\", "", ""));
  CHECK(named("", "", ""));
  CHECK(named("plain", "plain", "plain"));
  CHECK(named("d\\.hidden", ".hidden", ".hidden"));
  CHECK(named("d\\x.", "x.", "x"));
  CHECK(named("game:\\\xE4\xB8\xAD.xex", "\xE4\xB8\xAD.xex", "\xE4\xB8\xAD"));

  CHECK(based("a\\b\\c", "a\\b"));
  CHECK(based("a\\b\\c\\\\", "a\\b"));
  CHECK(based("a\\\\b", "a"));
  CHECK(based("\\a", ""));
  CHECK(based("a", ""));
  CHECK(based("\\\\", ""));
  CHECK(based("", ""));
  CHECK(based("game:\\a", "game:"));

  CHECK(canonical("a\\.\\b", '\\', "a\\b"));
  CHECK(canonical("a\\b\\..\\c", '\\', "a\\c"));
  CHECK(canonical("a/b\\c", '\\', "a\\b\\c"));
  CHECK(canonical("\\a\\..\\..\\b", '\\', "\\b"));
  CHECK(canonical("game:\\..\\x", '\\', "game:\\x"));
  CHECK(canonical("game:\\a\\..\\..\\x", '\\', "game:\\x"));
  CHECK(canonical("..", '\\', ""));
  CHECK(canonical("a\\..", '\\', ""));
  CHECK(canonical("\\", '\\', "\\"));
  CHECK(canonical("\\\\a\\\\b\\\\", '\\', "\\a\\b"));
  CHECK(canonical("/a/./b", '/', "/a/b"));
  CHECK(canonical("/a", '\\', "a"));
  CHECK(canonical("a\\...\\b", '\\', "a\\...\\b"));
  CHECK(canonical("", '\\', ""));
}

static void test_utf16(void) {
  /* 'a', e acute, a CJK character, a pair, then each half alone. */
  static const uint16_t wide[] = {'a', 0xE9, 0x4E2D, 0xD83D, 0xDE00,
                                  0xD83D, 'b', 0xDE00};
  static const char narrow[] =
      "a\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80\xEF\xBF\xBD" "b\xEF\xBF\xBD";
  char out[40], odd[1 + 16 * sizeof(uint16_t)];
  uint16_t back[16];
  size_t n;
  uint32_t points[8];
  size_t i, count;
  /* The other way is libretro-common's, a character at a time: the same
   * text, with U+FFFD for each half alone. */
  count = utf16_conv_utf32(points, 8, wide, 8);
  for (n = 0, i = 0; i < count; ++i) n += utf8_put(out + n, points[i]);
  CHECK(count == 7 && n == sizeof(narrow) - 1 && !memcmp(out, narrow, n));

  CHECK(xe_utf8_to_utf16(NULL, 0, narrow, 10) == 5);
  memset(back, 0x55, sizeof(back));
  CHECK(xe_utf8_to_utf16(back, 16, narrow, 10) == 5);
  CHECK(!memcmp(back, wide, 5 * sizeof(uint16_t)) && back[5] == 0x5555);
  memset(back, 0x55, sizeof(back));
  CHECK(xe_utf8_to_utf16(back, 4, narrow, 10) == 5);
  CHECK(back[2] == 0x4E2D && back[3] == 0x5555);
  /* At an odd address. */
  CHECK(xe_utf8_to_utf16(odd + 1, 16, narrow, 10) == 5);
  CHECK(!memcmp(odd + 1, wide, 5 * sizeof(uint16_t)));
  CHECK(xe_utf8_to_utf16(back, 16, "\xFF" "a", 2) == 2);
  CHECK(back[0] == 0xFFFD && back[1] == 'a');
}

static void test_buffer(void) {
  static char model[200000];
  xe_string_buffer buffer;
  size_t length = 0, i;
  unsigned long seed = 7;
  char *out;

  xe_string_buffer_init(&buffer, 0);
  CHECK(first_blocks == 1 && buffer.capacity == XE_STRING_BUFFER_STEP);
  CHECK(buffer.data && !buffer.data[0] && !buffer.length && !buffer.failed);

  xe_string_buffer_append_hex(&buffer, 0x0123ABCDu, 8, 0);
  xe_string_buffer_append_hex(&buffer, 0x0123ABCDu, 8, 1);
  xe_string_buffer_append_hex(&buffer,
      (((uint64_t)0xFEDCBA98u) << 32) | 0x76543210u, 16, 0);
  xe_string_buffer_append_hex(&buffer, 5, 16, 1);
  CHECK(!strcmp(buffer.data,
      "0123ABCD(0123ABCD)FEDCBA9876543210(0000000000000005)"));
  xe_string_buffer_reset(&buffer);
  CHECK(!buffer.length && !buffer.data[0]);

  /* Against a plain array, across several growths; terminated after every
   * step, and the block always holds the text and its terminator. */
  while (length < sizeof(model) - 600) {
    size_t n;
    seed = seed * 1103515245ul + 12345ul;
    n = (size_t)((seed >> 16) % 500);
    if (seed & 1) {
      for (i = 0; i < n; ++i) model[length + i] = (char)('a' + (i + n) % 26);
      xe_string_buffer_append(&buffer, model + length, n);
    } else if (seed & 2) {
      memset(model + length, '.', n);
      xe_string_buffer_fill(&buffer, '.', n);
    } else {
      /* Written in place. */
      out = xe_string_buffer_reserve(&buffer, n);
      CHECK(out == buffer.data + buffer.length);
      memset(out, '=', n);
      memset(model + length, '=', n);
      xe_string_buffer_commit(&buffer, n);
    }
    length += n;
    if (buffer.length != length || buffer.data[length] ||
        buffer.capacity < length + 1) {
      printf("FAIL: length, terminator or capacity at %lu\n",
             (unsigned long)length);
      ++failures;
      break;
    }
  }
  CHECK(!memcmp(buffer.data, model, length));
  CHECK(!buffer.failed && first_blocks == 1);

  /* Exactly full: room for nothing but the terminator, which is there. */
  xe_string_buffer_fill(&buffer, 'x', xe_string_buffer_room(&buffer));
  CHECK(xe_string_buffer_room(&buffer) == 0);
  CHECK(buffer.length == buffer.capacity - 1 && !buffer.data[buffer.length]);
  length = buffer.length;

  /* No memory: the addition is dropped, the text is as it was, and it is
   * said. The same for a size no block could have. */
  refuse = 1;
  xe_string_buffer_append_hex(&buffer, 1, 8, 1);
  CHECK(buffer.failed && buffer.length == length && !buffer.data[length]);
  buffer.failed = 0;
  refuse = 0;
  CHECK(!xe_string_buffer_reserve(&buffer, (size_t)-1));
  CHECK(buffer.failed && buffer.length == length && !buffer.data[length]);
  xe_string_buffer_append(&buffer, "!", 1);
  CHECK(buffer.length == length + 1 && buffer.data[length] == '!');
  xe_string_buffer_close(&buffer);

  /* Not even a first block: nothing to write to, and nothing written. */
  refuse = 1;
  xe_string_buffer_init(&buffer, 0);
  CHECK(buffer.failed && !buffer.data && !xe_string_buffer_room(&buffer));
  xe_string_buffer_append(&buffer, "abc", 3);
  xe_string_buffer_fill(&buffer, 'z', 4);
  xe_string_buffer_reset(&buffer);
  CHECK(!buffer.data && !buffer.length);
  /* Memory comes back, and so does the text. */
  refuse = 0;
  xe_string_buffer_append(&buffer, "abc", 3);
  CHECK(buffer.data && !strcmp(buffer.data, "abc") && buffer.length == 3);
  xe_string_buffer_close(&buffer);
}

int main(void) {
  test_characters();
  test_text();
  test_paths();
  test_utf16();
  test_buffer();
  if (failures) return 1;
  printf("PASS: UTF-8 text, paths, UTF-16 and the string buffer in C89\n");
  return 0;
}
