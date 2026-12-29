/* A directory of the host made here, listed and asked about. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_dir_list.h"

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define make_dir(path) _mkdir(path)
#define remove_dir(path) _rmdir(path)
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#define make_dir(path) mkdir(path, 0777)
#define remove_dir(path) rmdir(path)
#endif

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
  } while (0)

static char box[512];

static const char *in_box(const char *name) {
  static char path[1024];
  sprintf(path, "%s/%s", box, name);
  return path;
}

static void make_file(const char *name, unsigned size) {
  FILE *file = fopen(in_box(name), "wb");
  CHECK(file);
  while (size--) fputc('x', file);
  fclose(file);
}

int main(int argc, char **argv) {
  static const char *const expected[] = {"_1", "a.txt", "B.txt", "b2", "folder",
      "Z"};
  xe_dir_list list;
  xe_file_facts facts;
  char name[300];
  unsigned i;
  CHECK(argc == 2);
  sprintf(box, "%s/dir-list-box", argv[1]);
  make_dir(box);

  CHECK(xe_dir_list_read(&list, box) && !list.count);
  xe_dir_list_free(&list);
  CHECK(!xe_dir_list_read(&list, in_box("none")) && !list.count && !list.items);
  xe_dir_list_free(&list);
  CHECK(!xe_file_facts_read(in_box("none"), &facts) && !facts.written);

  make_file("Z", 0);
  make_file("b2", 3);
  make_file("a.txt", 5000);
  make_file("B.txt", 1);
  make_file("_1", 2);
  make_dir(in_box("folder"));
  CHECK(!xe_dir_list_read(&list, in_box("Z")));
  CHECK(xe_dir_list_read(&list, box) && list.count == 6);
  /* By upper case, _ is after the letters. */
  for (i = 0; i < 6; ++i) {
    const xe_dir_item *const item = &list.items[i];
    CHECK(!strcmp(item->name, expected[(i + 1) % 6]));
    CHECK(item->length == strlen(item->name));
    CHECK(xe_file_facts_read(in_box(item->name), &facts));
    CHECK(facts.size == item->facts.size &&
        facts.directory == item->facts.directory);
    CHECK(facts.directory == !strcmp(item->name, "folder"));
    /* After 2020 and before 2100. */
    CHECK(facts.written > (uint64_t)132223104 * 1000000000 &&
        facts.written < (uint64_t)157469184 * 1000000000);
  }
  CHECK(list.items[0].facts.size == 5000 && list.items[1].facts.size == 1);
  xe_dir_list_free(&list);
  CHECK(!list.items && !list.names);

#ifndef _WIN32
  {
    /* Nanoseconds are kept, and links are what they lead to. */
    struct timespec times[2];
    times[0].tv_sec = times[1].tv_sec = 1000000000;
    times[0].tv_nsec = 0;
    times[1].tv_nsec = 123456700;
    CHECK(!utimensat(AT_FDCWD, in_box("Z"), times, 0));
    CHECK(xe_file_facts_read(in_box("Z"), &facts));
    CHECK(facts.accessed == (uint64_t)126444736 * 1000000000);
    CHECK(facts.written == facts.accessed + 1234567);
    CHECK(!symlink("folder", in_box("link")) &&
        !symlink("nowhere", in_box("broken")));
    CHECK(xe_dir_list_read(&list, box) && list.count == 8);
    CHECK(!strcmp(list.items[3].name, "broken") &&
        !list.items[3].facts.directory && list.items[3].facts.written);
    CHECK(!strcmp(list.items[5].name, "link") && list.items[5].facts.directory);
    xe_dir_list_free(&list);
    CHECK(!remove(in_box("link")) && !remove(in_box("broken")));
  }
#endif

  /* Enough for the names and the items to move several times. */
  for (i = 0; i < 400; ++i) {
    memset(name, 'n', sizeof(name));
    sprintf(name + 100 + i % 100, "%03u", 399 - i);
    name[0] = (char)(i % 2 ? 'q' : 'Q');
    sprintf(name + 1, "%03u", 399 - i);
    name[4] = 'n';
    make_file(name, i % 7);
  }
  CHECK(xe_dir_list_read(&list, box) && list.count == 406);
  for (i = 0; i < 400; ++i) {
    const xe_dir_item *const item = &list.items[4 + i];
    CHECK((item->name[0] == 'q' || item->name[0] == 'Q') &&
        (unsigned)atoi(item->name + 1) == i);
    CHECK(item->length == 103 + (399 - i) % 100 &&
        strlen(item->name) == item->length);
    CHECK(item->facts.size == (399 - i) % 7);
  }
  for (i = 0; i < list.count; ++i) {
    const char *const path = in_box(list.items[i].name);
    CHECK(!(list.items[i].facts.directory ? remove_dir(path) : remove(path)));
  }
  xe_dir_list_free(&list);
  CHECK(!remove_dir(box));
  puts("PASS: directories listed in one order, with sizes, times and links");
  return 0;
}
