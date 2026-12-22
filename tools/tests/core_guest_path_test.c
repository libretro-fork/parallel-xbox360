/* libretro/core_guest_path.h: case-blind compare, the component walk and
 * the canonical test the file system's path lookups go by. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_guest_path.h"

static int failures;

static void check(int ok, const char *what) {
  if (!ok) { printf("FAIL: %s\n", what); ++failures; }
}

static void walk(const char *path, const char *want) {
  char got[128];
  size_t cursor = 0, length, used = 0, size = strlen(path);
  const char *part;
  while ((part = xe_guest_path_next(path, size, &cursor, &length)) != NULL) {
    memcpy(got + used, part, length); used += length; got[used++] = '|';
  }
  got[used] = '\0';
  if (strcmp(got, want) || cursor != size ||
      xe_guest_path_next(path, size, &cursor, &length) || length) {
    printf("FAIL: walk \"%s\": \"%s\", want \"%s\"\n", path, got, want);
    ++failures;
  }
}

static void canonical(const char *path, int want) {
  if (xe_guest_path_is_canonical(path, strlen(path)) != want) {
    printf("FAIL: canonical \"%s\" is not %d\n", path, want);
    ++failures;
  }
}

int main(void) {
  unsigned a, b;
  /* Every pair of bytes: equal when the same, or the same letter. */
  for (a = 0; a < 256; ++a) for (b = 0; b < 256; ++b) {
    char l = (char)a, r = (char)b;
    unsigned la = a >= 'A' && a <= 'Z' ? a + 32 : a;
    unsigned lb = b >= 'A' && b <= 'Z' ? b + 32 : b;
    if (xe_guest_path_equal_case(&l, &r, 1) != (la == lb)) {
      printf("FAIL: bytes %u and %u\n", a, b);
      return 1;
    }
  }
  check(xe_guest_path_equal_case("", "x", 0), "empty");
  check(xe_guest_path_equal_case("Game:\\Data.BIN", "game:\\data.bin", 14), "letters");
  check(!xe_guest_path_equal_case("data1", "data2", 5), "last byte");
  check(xe_guest_path_equal_case("data1", "DATA2", 4), "prefix");
  /* "@" and "`", "[" and "{" sit a case apart without being letters. */
  check(!xe_guest_path_equal_case("@[", "`{", 2), "not letters");
  check(xe_guest_path_equal_case("\xc3\x89t\xc3\xa9", "\xc3\x89T\xc3\xa9", 5), "beyond ASCII, same");
  check(!xe_guest_path_equal_case("\xc3\x89", "\xc3\xa9", 2), "beyond ASCII, not folded");

  walk("", "");
  walk("\\", "");
  walk("a", "a|");
  walk("\\Device\\Cdrom0\\default.xex", "Device|Cdrom0|default.xex|");
  walk("a/b\\\\c//", "a|b|c|");
  walk("game:\\..\\x", "game:|..|x|");

  canonical("", 1);
  canonical("a", 1);
  canonical("\\Device\\Cdrom0\\default.xex", 1);
  canonical("game:\\media\\a.b..c\\...", 1);
  canonical(".x\\x.\\..x", 1);
  canonical("\\", 0);
  canonical("a\\", 0);
  canonical("a\\\\b", 0);
  canonical("\\\\a", 0);
  canonical("a/b", 0);
  canonical(".", 0);
  canonical("..", 0);
  canonical("a\\.\\b", 0);
  canonical("a\\..\\b", 0);
  canonical("a\\..", 0);
  canonical(".\\a", 0);
  if (failures) return 1;
  puts("PASS: case-blind bytes, component walk, canonical paths");
  return 0;
}
