/* libretro/core_content_name.h: which of the names a title can put in its
 * content data name one entry of the directory packages are kept in. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_content_name.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static int ok(const char *name) {
  return xe_content_name_ok(name, strlen(name));
}

int main(void) {
  char name[42];
  unsigned c;

  /* What titles use: words, hex ids, dots and spaces inside. */
  CHECK(ok("save"));
  CHECK(ok("savegame.sav"));
  CHECK(ok("SAVE 01"));
  CHECK(ok("My Save (2).dat"));
  CHECK(ok("0123456789ABCDEF0123456789ABCDEF01234567"));
  CHECK(ok("a"));
  CHECK(ok(".hidden"));
  CHECK(ok("..a"));
  CHECK(ok("a.."));
  CHECK(ok("a b"));
  CHECK(ok("!#$%&'()-@[]^_`{}~"));
  CHECK(ok("\xC3\xA9t\xC3\xA9"));

  /* No name at all. */
  CHECK(!ok(""));
  CHECK(!xe_content_name_ok(NULL, 0));
  CHECK(!xe_content_name_ok(NULL, 4));
  CHECK(!xe_content_name_ok("save", 0));

  /* The directory, its parent, and what Windows makes of trailing dots
   * and spaces. */
  CHECK(!ok("."));
  CHECK(!ok(".."));
  CHECK(!ok("..."));
  CHECK(!ok(" "));
  CHECK(!ok("  "));
  CHECK(!ok(". ."));
  CHECK(!ok(".. "));
  CHECK(!ok(" .."));

  /* Somewhere else. */
  CHECK(!ok("../save"));
  CHECK(!ok("..\\save"));
  CHECK(!ok("a/b"));
  CHECK(!ok("a\\b"));
  CHECK(!ok("/save"));
  CHECK(!ok("\\save"));
  CHECK(!ok("save/"));
  CHECK(!ok("save\\"));
  CHECK(!ok("c:"));
  CHECK(!ok("c:save"));
  CHECK(!ok("save:stream"));
  CHECK(!ok("a/../b"));

  /* Every byte on its own between two letters: the control characters,
   * the separators and the colon are out, the rest in. */
  for (c = 1; c < 256; ++c) {
    int expected = !(c < 0x20 || c == 0x7F || c == '/' || c == '\\' ||
                     c == ':');
    name[0] = 'a';
    name[1] = (char)c;
    name[2] = 'b';
    CHECK(xe_content_name_ok(name, 3) == expected);
  }
  /* A zero byte inside the length given. */
  CHECK(!xe_content_name_ok("a\0b", 3));
  CHECK(xe_content_name_ok("a\0b", 1));

  /* Only the bytes counted are looked at: all 42 of a full name, and no
   * terminator after them. */
  memset(name, 'x', sizeof(name));
  CHECK(xe_content_name_ok(name, sizeof(name)));
  name[41] = '/';
  CHECK(!xe_content_name_ok(name, sizeof(name)));
  CHECK(xe_content_name_ok(name, sizeof(name) - 1));
  memset(name, '.', sizeof(name));
  CHECK(!xe_content_name_ok(name, sizeof(name)));
  name[41] = 'x';
  CHECK(xe_content_name_ok(name, sizeof(name)));
  CHECK(!xe_content_name_ok(name, sizeof(name) - 1));

  CHECK(XE_CONTENT_THUMBNAIL_MAX == 16384);

  if (failures) {
    printf("core_content_name_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_content_name_test: ok\n");
  return 0;
}
