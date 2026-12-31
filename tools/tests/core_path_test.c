/* The parts of paths of the host's, and of their joins. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_path.h"

static void check(const char *path, const char *parent, const char *name,
    const char *extension, int joins) {
  const size_t length = strlen(path);
  const size_t up = xe_path_parent(path, length);
  /* Behind it is what another path could go on with. */
  char more[128];
  sprintf(more, "%s/x.y", path);
  if (up != strlen(parent) || memcmp(path, parent, up) ||
      strcmp(path + xe_path_name(path, length), name) ||
      strcmp(path + xe_path_extension(path, length), extension) ||
      xe_path_joins(path, length) != joins ||
      xe_path_parent(more, length) != up ||
      xe_path_name(more, length) != xe_path_name(path, length) ||
      xe_path_extension(more, length) != xe_path_extension(path, length)) {
    printf("FAIL %s: %u %s %s %d\n", path, (unsigned)up,
        path + xe_path_name(path, length),
        path + xe_path_extension(path, length), xe_path_joins(path, length));
    exit(1);
  }
}

int main(void) {
  check("", "", "", "", 0);
  check("/", "/", "", "", 0);
  check("a", "", "a", "", 1);
  check("a.b", "", "a.b", ".b", 1);
  check("/a", "/", "a", "", 1);
  check("/a/", "/a", "", "", 0);
  check("/a/b.iso", "/a", "b.iso", ".iso", 1);
  check("/a//b.tar.gz", "/a", "b.tar.gz", ".gz", 1);
  check("a.d/b", "a.d", "b", "", 1);
  /* A dot in front is part of the name. */
  check("/a/.hidden", "/a", ".hidden", "", 1);
  check("/a/.hidden.x", "/a", ".hidden.x", ".x", 1);
  check(".", "", ".", "", 1);
  check("..", "", "..", "", 1);
  check("a/..", "a", "..", "", 1);
  check("a.", "", "a.", ".", 1);
  check("a/b..c", "a", "b..c", ".c", 1);
  check("\xe6\x97\xa5/\xc3\xa9.xex", "\xe6\x97\xa5", "\xc3\xa9.xex", ".xex", 1);
#ifdef _WIN32
  check("C:\\a/b\\c.d", "C:\\a/b", "c.d", ".d", 1);
  check("C:\\", "C:\\", "", "", 0);
  check("C:\\a", "C:\\", "a", "", 1);
  check("C:a", "C:", "a", "", 1);
  check("C:", "C:", "", "", 0);
  check("\\\\server\\share\\a", "\\\\server\\share", "a", "", 1);
  check("a\\", "a", "", "", 0);
  check("//a", "//", "a", "", 1);
#else
  check("//a", "/", "a", "", 1);
  check("a\\b.c/d", "a\\b.c", "d", "", 1);
  check("/a/b\\c", "/a", "b\\c", "", 1);
  check("C:", "", "C:", "", 1);
#endif
  puts("PASS paths taken apart");
  return 0;
}
