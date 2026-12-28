/* core_name_index.h, core_path_links.h and core_source_map.h against plain
 * lists of the same things. */
#include "libretro/core_name_index.h"
#include "libretro/core_path_links.h"
#include "libretro/core_source_map.h"

#include <stdio.h>

#define CHECK(x)                                                     \
  do {                                                               \
    if (!(x)) {                                                      \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);           \
      exit(1);                                                       \
    }                                                                \
  } while (0)

static uint32_t random_state = 1;

static uint32_t next_random(uint32_t limit) {
  random_state = random_state * 1664525u + 1013904223u;
  return (random_state >> 8) % limit;
}

#define FILES 1500

typedef struct file {
  xe_name_node node;
  char name[16];
  uint32_t number; /* the lower ones came first */
  int in;
} file;

static void names(void) {
  static file files[FILES];
  static xe_name_index index;
  uint32_t i, j, k, number = 0, count = 0;
  char name[16];
  CHECK(!xe_name_index_find(&index, "", 0));
  for (i = 0; i < 60000; ++i) {
    file *f = &files[next_random((i / 5000) % 2 ? FILES : 12)];
    if (!f->in) {
      /* Few enough names that some are there more than once. */
      f->node.length = (size_t)sprintf(f->name,
          next_random(2) ? "Data%u.BIN" : "dAtA%u.bin",
          (unsigned)next_random(1000));
      f->node.name = f->name;
      f->number = ++number;
      f->in = 1;
      ++count;
      xe_name_index_add(&index, &f->node);
    } else if (next_random(3)) {
      f->in = 0;
      --count;
      xe_name_index_remove(&index, &f->node);
      xe_name_index_remove(&index, &f->node);
    }
    CHECK(index.count == count);
    if (i % 4) continue;
    j = (uint32_t)sprintf(name, "DATA%u.bin", (unsigned)next_random(1000));
    f = NULL;
    for (k = 0; k < FILES; ++k)
      if (files[k].in && files[k].node.length == j &&
          xe_guest_path_equal_case(files[k].name, name, j) &&
          (!f || files[k].number < f->number)) f = &files[k];
    CHECK(xe_name_index_find(&index, name, j) == (f ? &f->node : NULL));
  }
  xe_name_index_free(&index);
}

static void links_to(xe_path_link *links, const char *path,
    const char *expected) {
  char out[64];
  size_t length = 99;
  const xe_path_links_result result = xe_path_links_resolve(links, path,
      strlen(path), out, sizeof(out), &length);
  if (!expected) {
    CHECK(result == XE_PATH_LINKS_NONE && length == strlen(path));
    return;
  }
  CHECK(result == XE_PATH_LINKS_RESOLVED && length == strlen(expected));
  CHECK(!memcmp(out, expected, length));
}

static bool link(xe_path_link **links, const char *name, const char *target) {
  return xe_path_links_add(links, name, strlen(name), target,
      strlen(target));
}

static void links(void) {
  xe_path_link *all = NULL;
  char out[64], path[80];
  size_t length;
  links_to(all, "game:\\a", NULL);
  CHECK(!link(&all, "", "x") && !xe_path_links_remove(&all, "d:", 2));
  CHECK(link(&all, "d:", "\\Device\\Cdrom0"));
  CHECK(link(&all, "game:", "d:"));
  CHECK(!link(&all, "GAME:", "other"));
  /* Either way round, the longer one is meant. */
  CHECK(link(&all, "\\Save", "\\Device\\A"));
  CHECK(link(&all, "\\Save1", "\\Device\\B\\"));
  CHECK(link(&all, "\\Sav", "\\Device\\C"));
  CHECK(link(&all, "gone:", ""));
  links_to(all, "Game:\\x/y", "\\Device\\Cdrom0\\x\\y");
  links_to(all, "\\SAVE\\f", "\\Device\\A\\f");
  links_to(all, "\\save1\\\\f", "\\Device\\B\\f");
  links_to(all, "\\sav", "\\Device\\C");
  links_to(all, "\\Sa", NULL);
  links_to(all, "gone:", "");
  CHECK(xe_path_links_find(all, "\\sAVE", 5));
  CHECK(!xe_path_links_find(all, "\\Save12", 7));
  CHECK(xe_path_links_match(all, "\\Save12", 7) ==
      xe_path_links_find(all, "\\Save1", 6));
  CHECK(xe_path_links_remove(&all, "\\save1", 6));
  links_to(all, "\\Save1", "\\Device\\A1");
  /* To the last byte, and one more. */
  memset(path, 'n', sizeof(path));
  memcpy(path, "\\Sav", 4);
  length = sizeof(out) - strlen("\\Device\\C") + 4;
  CHECK(xe_path_links_resolve(all, path, length, out, sizeof(out), &length) ==
      XE_PATH_LINKS_RESOLVED && length == sizeof(out));
  length = sizeof(out) - strlen("\\Device\\C") + 5;
  CHECK(xe_path_links_resolve(all, path, length, out, sizeof(out), &length) ==
      XE_PATH_LINKS_TOO_LONG);
  CHECK(link(&all, "a:", "b:") && link(&all, "b:", "a:"));
  CHECK(xe_path_links_resolve(all, "a:\\", 3, out, sizeof(out), &length) ==
      XE_PATH_LINKS_ENDLESS);
  xe_path_links_free(&all);
  CHECK(!all);
}

static void source_maps(void) {
  static xe_source_mark plain[20000];
  static xe_source_marks marks;
  xe_source_map map;
  uint32_t round, i, j, count, start, code, guest, found;
  memset(&map, 0, sizeof(map));
  CHECK(!xe_source_map_guest(&map, 0, &guest));
  CHECK(!xe_source_map_code(&map, 0, &code));
  for (round = 0; round < 400; ++round) {
    count = next_random(round % 10 ? 300 : 20000);
    start = 0x82000000u + next_random(0x100000) * 4;
    xe_source_marks_begin(&marks);
    code = next_random(100);
    for (i = 0; i < count; ++i) {
      /* Blocks in another order than the guest's, some in front of the
       * function's start and some code of no size. */
      plain[i].guest = start + (i ^ (round % 8)) * 4 -
          (round % 7 == 3 ? 64 : 0);
      plain[i].code = code;
      code += next_random(round % 5 == 4 ? 200 : 14);
      xe_source_marks_add(&marks, plain[i].guest, plain[i].code);
    }
    xe_source_map_set(&map, &marks, start);
    CHECK(map.count == count);
    if (count && count < 300 && round % 7 != 3) CHECK(!map.wide);
    for (i = 0; i < 200; ++i) {
      j = next_random(code + 20);
      found = 0;
      while (found < count && plain[found].code <= j) ++found;
      CHECK(xe_source_map_guest(&map, j, &guest) == (count != 0));
      if (count) CHECK(guest == plain[found ? found - 1 : 0].guest);
      guest = start - 80 + next_random(count + 40) * 4;
      for (j = 0; j < count && plain[j].guest != guest;) ++j;
      CHECK(xe_source_map_code(&map, guest, &found) == (j < count));
      if (j < count) CHECK(found == plain[j].code);
    }
  }
  marks.incomplete = true;
  xe_source_map_set(&map, &marks, start);
  CHECK(!map.count && !map.entries);
  xe_source_marks_free(&marks);
  xe_source_map_free(&map);
}

int main(void) {
  names();
  links();
  source_maps();
  printf("PASS: names in directories, links of paths and source maps\n");
  return 0;
}
