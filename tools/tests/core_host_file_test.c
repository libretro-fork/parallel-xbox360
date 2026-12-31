#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
/* Files made, written, cut, renamed and removed in a directory made here. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "libretro/core_data_folder.h"
#include "libretro/core_dir_list.h"
#include "libretro/core_file_time.h"
#include "libretro/core_host_file.h"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
  } while (0)

static char box[512];
/* More than one can be in use at once. */
static const char *in_box(const char *name) {
  static char paths[4][1024];
  static unsigned next;
  char *const path = paths[next++ % 4];
  sprintf(path, "%s/%s", box, name);
  return path;
}
static uint64_t size_of(const char *name) {
  xe_file_facts facts;
  CHECK(xe_file_facts_read(in_box(name), &facts));
  return facts.size;
}

static void test_files(void) {
  const uint32_t both = XE_HOST_READ_DATA | XE_HOST_WRITE_DATA;
  xe_host_file file, other;
  xe_file_facts facts;
  char data[64];
  size_t done = 99;
  CHECK(!xe_host_file_open(&file, in_box("a"), XE_HOST_READ));
  CHECK(xe_host_exists(in_box("a")) == 0 && xe_host_exists(in_box("a/b")) == 0);
  CHECK(xe_host_make_file(in_box("a")) && xe_host_exists(in_box("a")) == 1);
  CHECK(xe_host_file_open(&file, in_box("a"), both | XE_HOST_WRITE_TIMES));
  CHECK(!xe_host_file_read(&file, 0, data, 4, &done) && !done);
  CHECK(xe_host_file_read(&file, 0, data, 0, &done) && !done);
  CHECK(xe_host_file_write(&file, 3, "hello", 5, &done) && done == 5);
  CHECK(xe_host_file_write(&file, 0, "", 0, &done) && !done);
  CHECK(xe_host_file_read(&file, 0, data, sizeof(data), &done) && done == 8);
  CHECK(!memcmp(data, "\0\0\0hello", 8));
  CHECK(!xe_host_file_read(&file, 8, data, 4, &done) && !done);
  /* Past what 32 bits count, which most hosts keep as a hole. */
  if (xe_host_file_write(&file, ((uint64_t)1 << 32) + 1, "far", 3, &done)) {
    CHECK(done == 3 && size_of("a") == ((uint64_t)1 << 32) + 4);
    CHECK(xe_host_file_read(&file, ((uint64_t)1 << 32) + 2, data, 9, &done) &&
        done == 2 && !memcmp(data, "ar", 2));
  }
  CHECK(xe_host_file_set_length(&file, 5) && size_of("a") == 5);
  /* Through another, which can only add, wherever it is told to. */
  CHECK(xe_host_file_open(&other, in_box("a"), XE_HOST_APPEND_DATA));
  CHECK(xe_host_file_write(&other, 0, "xy", 2, &done) && done == 2);
  CHECK(!xe_host_file_read(&other, 0, data, 1, &done));
  CHECK(xe_host_file_write(&other, 1, "z", 1, &done));
  xe_host_file_close(&other);
  CHECK(xe_host_file_read(&file, 3, data, 9, &done) && done == 5 &&
      !memcmp(data, "hexyz", 5));
  /* Times, by themselves. */
  CHECK(xe_host_file_set_times(&file, 0, 0,
      XE_FILE_TIME_1970 + (uint64_t)1000000000 * XE_FILE_TIME_SECOND));
  xe_host_file_close(&file);
  CHECK(xe_file_facts_read(in_box("a"), &facts));
  CHECK(facts.written ==
      XE_FILE_TIME_1970 + (uint64_t)1000000000 * XE_FILE_TIME_SECOND);
  CHECK(facts.accessed > facts.written);
  /* To read from alone. */
  CHECK(xe_host_file_open(&file, in_box("a"), XE_HOST_READ));
  CHECK(!xe_host_file_write(&file, 0, "no", 2, &done) && !done);
  CHECK(xe_host_file_read(&file, 0, data, 3, &done) && done == 3);
  xe_host_file_close(&file);
  CHECK(xe_host_resize(in_box("a"), 2) && size_of("a") == 2);
  CHECK(xe_host_resize(in_box("a"), 9) && size_of("a") == 9);
  CHECK(!xe_host_resize(in_box("none"), 2));
  CHECK(xe_host_make_file(in_box("a")) && !size_of("a"));
}

static void test_names(void) {
  xe_host_file file;
  uint64_t one[2], two[2];
  size_t done;
  char data[8];
  int there = 9;
  CHECK(xe_host_make_directory(in_box("d/e/f"), &there) && !there);
  CHECK(!xe_host_make_directory(in_box("d/e/f"), &there) && there == 1);
  CHECK(!xe_host_make_directory(in_box("a"), &there) && !there);
  CHECK(!xe_host_make_directory(in_box("a/b/c"), &there) && !there);
  CHECK(xe_host_make_directory(in_box("d//g/"), NULL));
  CHECK(xe_host_exists(in_box("d/g")) == 1);
  CHECK(xe_host_directory_empty(in_box("d/e/f")) == 1);
  CHECK(xe_host_directory_empty(in_box("d/e")) == 0);
  CHECK(xe_host_directory_empty(in_box("a")) == -1);
  CHECK(xe_host_directory_empty(in_box("none")) == -1);
  /* A directory by another way is the same one. */
  CHECK(xe_host_identity(in_box("d/e"), one) &&
      xe_host_identity(in_box("d/e/f/.."), two) && !memcmp(one, two, sizeof(one)));
  CHECK(xe_host_identity(in_box("d/e/f"), two) && memcmp(one, two, sizeof(one)));
  CHECK(!xe_host_identity(in_box("none"), two));
  /* Open, a directory can be deleted and a file renamed or deleted. */
  CHECK(xe_host_file_open(&file, in_box("d/e"), XE_HOST_READ | XE_HOST_WRITE));
  xe_host_file_close(&file);
  CHECK(xe_host_file_open(&file, in_box("a"), XE_HOST_READ | XE_HOST_WRITE));
  CHECK(xe_host_file_write(&file, 0, "kept", 4, &done));
  CHECK(xe_host_make_file(in_box("b")) && xe_host_rename(in_box("a"), in_box("b")));
  CHECK(!xe_host_exists(in_box("a")) && size_of("b") == 4);
  CHECK(xe_host_file_read(&file, 0, data, 8, &done) && done == 4);
  xe_host_file_close(&file);
  CHECK(!xe_host_rename(in_box("a"), in_box("c")));
  CHECK(xe_host_rename(in_box("d/e"), in_box("d/h")) &&
      xe_host_exists(in_box("d/h/f")) == 1);
  /* Not in ASCII. */
  CHECK(xe_host_rename(in_box("b"), in_box("d/\xc3\xa9\xe3\x81\x82")));
  CHECK(size_of("d/\xc3\xa9\xe3\x81\x82") == 4);
  /* Gone is gone, and what is not a file or not empty stays. */
  CHECK(!xe_host_remove_file(in_box("d")) && !xe_host_remove_directory(in_box("d")));
  CHECK(xe_host_remove_file(in_box("d/\xc3\xa9\xe3\x81\x82")));
  CHECK(xe_host_remove_file(in_box("d/\xc3\xa9\xe3\x81\x82")));
  CHECK(xe_host_remove_directory(in_box("d/h/f")));
  CHECK(xe_host_remove_directory(in_box("d/h/f")));
  CHECK(xe_host_remove_directory(in_box("d/h")) &&
      xe_host_remove_directory(in_box("d/g")) && xe_host_remove_directory(in_box("d")));
  CHECK(xe_host_directory_empty(box) == 1);
}

/* All there is under a name goes, and nothing that is only led to. */
static void test_tree(void) {
  uint64_t total = 0, unused = 1;
  char *path;
  CHECK(xe_host_remove_tree(in_box("none")));
  CHECK(xe_host_make_directory(in_box("tree/a/b/c"), NULL));
  CHECK(xe_host_make_directory(in_box("kept/in"), NULL));
  CHECK(xe_host_make_file(in_box("kept/file")));
  CHECK(xe_host_make_file(in_box("tree/a/one")));
  CHECK(xe_host_make_file(in_box("tree/a/b/c/\xc3\xa9\xe3\x81\x82")));
#ifndef _WIN32
  CHECK(!symlink("../../kept", in_box("tree/a/link")));
  CHECK(!symlink("nowhere", in_box("tree/a/broken")));
  CHECK(!symlink("kept", in_box("link")));
  CHECK(xe_host_remove_tree(in_box("link")) && !xe_host_exists(in_box("link")));
#endif
  CHECK(xe_host_remove_tree(in_box("tree")) && !xe_host_exists(in_box("tree")));
  CHECK(xe_host_exists(in_box("kept/in")) == 1);
  CHECK(xe_host_exists(in_box("kept/file")) == 1);
  CHECK(xe_host_remove_tree(in_box("kept/file")));
  CHECK(!xe_host_exists(in_box("kept/file")));
  CHECK(xe_host_remove_tree(in_box("kept")) && !xe_host_exists(in_box("kept")));

  CHECK(xe_host_space(box, &total, &unused) && total && unused <= total);
  CHECK(!xe_host_space(in_box("none"), &total, &unused));

  path = xe_host_absolute("some/where");
  CHECK(path && strlen(path) > strlen("/some/where"));
#ifdef _WIN32
  CHECK(path[1] == ':');
#else
  CHECK(path[0] == '/' && !strcmp(path + strlen(path) - 11, "/some/where"));
#endif
  free(path);
  path = xe_host_absolute(box);
  CHECK(path && xe_host_exists(path) == 1);
  free(path);
#ifndef _WIN32
  path = xe_host_absolute("/some/where");
  CHECK(path && !strcmp(path, "/some/where"));
  free(path);
#endif
}

/* What was kept under the name from before is found under the new one. */
static void test_data_folder(void) {
  char path[600], again[600], small[8];
  sprintf(path, "%s/" XE_DATA_FOLDER "/save", box);
  xe_host_remove_file(path);
  xe_host_remove_directory(in_box(XE_DATA_FOLDER));
  CHECK(!xe_data_folder(box, small, sizeof(small)));
  CHECK(xe_data_folder(box, path, sizeof(path)) && !xe_host_exists(path));
  CHECK(!strcmp(path, in_box(XE_DATA_FOLDER)));
  CHECK(xe_host_make_directory(in_box(XE_DATA_FOLDER_BEFORE), NULL));
  sprintf(again, "%s/" XE_DATA_FOLDER_BEFORE "/save", box);
  CHECK(xe_host_make_file(again));
  CHECK(xe_data_folder(box, again, sizeof(again)) && !strcmp(path, again));
  CHECK(!xe_host_exists(in_box(XE_DATA_FOLDER_BEFORE)));
  strcat(again, "/save");
  CHECK(xe_host_exists(again) == 1);
  /* With both the new one is it, and the other is left alone. */
  CHECK(xe_host_make_directory(in_box(XE_DATA_FOLDER_BEFORE), NULL));
  CHECK(xe_data_folder(box, path, sizeof(path)) && !strcmp(path, in_box(XE_DATA_FOLDER)));
  CHECK(xe_host_exists(in_box(XE_DATA_FOLDER_BEFORE)) == 1);
  CHECK(xe_host_remove_file(again) && xe_host_remove_directory(path));
  CHECK(xe_host_remove_directory(in_box(XE_DATA_FOLDER_BEFORE)));
}

int main(int argc, char **argv) {
  CHECK(argc == 2);
  sprintf(box, "%s/host-file-box", argv[1]);
  /* What a run that failed left. */
  xe_host_remove_file(in_box("a"));
  xe_host_remove_file(in_box("b"));
  xe_host_make_directory(box, NULL);
  test_files();
  test_names();
  test_tree();
  test_data_folder();
  CHECK(xe_host_remove_directory(box) && !xe_host_exists(box));
  puts("PASS: host files and names");
  return 0;
}
