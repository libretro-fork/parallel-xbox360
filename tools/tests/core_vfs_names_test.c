/* libretro/core_vfs_names.h: an entry's absolute path, path and name as
 * one text. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_vfs_names.h"

static int failures;

/* Builds the names of @path on @mount and compares all three. */
static void check(int line, const char *mount, const char *path,
    const char *absolute, const char *name) {
  char out[96];
  xe_vfs_names names;
  size_t mount_size = strlen(mount), path_size = strlen(path), length;
  memset(out, '#', sizeof(out));
  length = xe_vfs_names_build(out, mount, mount_size, path, path_size, &names);
  if (length != strlen(absolute) || memcmp(out, absolute, length) ||
      out[length] != '#' ||
      length > xe_vfs_names_capacity(mount_size, path_size) ||
      /* The path is the tail. */
      names.path_offset != length - path_size ||
      memcmp(out + names.path_offset, path, path_size) ||
      names.name_length != strlen(name) ||
      names.name_offset + names.name_length > length ||
      names.name_offset < names.path_offset ||
      memcmp(out + names.name_offset, name, names.name_length)) {
    printf("FAIL: line %d: \"%s\" + \"%s\"\n", line, mount, path);
    ++failures;
  }
}
#define CHECK_NAMES(m, p, a, n) check(__LINE__, m, p, a, n)

int main(void) {
  CHECK_NAMES("\\Device\\Cdrom0", "media\\movie.bik",
              "\\Device\\Cdrom0\\media\\movie.bik", "movie.bik");
  CHECK_NAMES("\\Device\\Cdrom0", "default.xex",
              "\\Device\\Cdrom0\\default.xex", "default.xex");
  /* The root: no path, no name, no separator added. */
  CHECK_NAMES("\\Device\\Cdrom0", "", "\\Device\\Cdrom0", "");
  /* A mount path that ends with the separator gets no second one. */
  CHECK_NAMES("game:\\", "a\\b", "game:\\a\\b", "b");
  CHECK_NAMES("", "a\\b", "a\\b", "b");
  CHECK_NAMES("", "", "", "");
  /* A path that ends with separators is named by what is before them. */
  CHECK_NAMES("d:", "dir\\sub\\\\", "d:\\dir\\sub\\\\", "sub");
  CHECK_NAMES("d:", "\\", "d:\\\\", "");
  /* The same joining makes a child's path from its parent's. */
  CHECK_NAMES("media", "movie.bik", "media\\movie.bik", "movie.bik");
  CHECK_NAMES("", "movie.bik", "movie.bik", "movie.bik");
  if (failures) return 1;
  printf("PASS: entry names as one text\n");
  return 0;
}
