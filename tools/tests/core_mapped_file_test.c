/* Files and parts of them as memory, in a directory given. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_mapped_file.h"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
  } while (0)
#define LENGTH 200001

static unsigned char byte_at(size_t at) {
  return (unsigned char)(at * 31 + (at >> 8));
}
static uint64_t size_of(const xe_host_file *file) {
  uint64_t size = 0;
  unsigned char data[512];
  size_t done;
  while (xe_host_file_read(file, size, data, sizeof(data), &done)) size += done;
  return size;
}

int main(int argc, char **argv) {
  /* No boundary of a host's, one of each, and those next to them. */
  static const size_t offsets[] = {0, 1, 4095, 4096, 4097, 16384, 65535, 65536,
      65537, 131072, 131073, LENGTH - 1};
  static unsigned char all[LENGTH];
  char path[1024];
  xe_mapped_file file, other;
  xe_host_file plain;
  size_t done, i, j;
  CHECK(argc == 2 && strlen(argv[1]) < 900);
  sprintf(path, "%s/mapped-\xc3\xa9\xe3\x81\x82", argv[1]);
  xe_host_remove_file(path);
  CHECK(!xe_mapped_file_open(&file, path, 0, 0, 0) && !file.data && !file.open);
  CHECK(!xe_mapped_file_open(&file, path, 1, 0, 9) && !xe_host_exists(path));
  /* Closing one that is not open does nothing. */
  CHECK(xe_mapped_file_close(&file, 5));
  CHECK(xe_host_make_file(path));
  CHECK(!xe_mapped_file_open(&file, path, 0, 0, 0)); /* nothing there */
  CHECK(!xe_mapped_file_open(&file, argv[1], 0, 0, 0)); /* a directory */
  for (i = 0; i < LENGTH; ++i) all[i] = byte_at(i);
  CHECK(xe_host_file_open(&plain, path, XE_HOST_READ | XE_HOST_WRITE));
  CHECK(xe_host_file_write(&plain, 0, all, LENGTH, &done) && done == LENGTH);

  for (i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) {
    const size_t at = offsets[i];
    CHECK(xe_mapped_file_open(&file, path, 0, at, 0));
    CHECK(file.size == LENGTH - at && !memcmp(file.data, all + at, file.size));
    CHECK(xe_mapped_file_open(&other, path, 0, at, 1));
    CHECK(other.size == 1 && *other.data == all[at]);
    CHECK(xe_mapped_file_close(&other, 0) && !other.data && !other.size);
    CHECK(xe_mapped_file_close(&file, 0));
  }
  CHECK(!xe_mapped_file_open(&file, path, 0, LENGTH, 0));
  CHECK(!xe_mapped_file_open(&file, path, 0, LENGTH, 1));
  CHECK(!xe_mapped_file_open(&file, path, 0, LENGTH - 1, 2));
  CHECK(!xe_mapped_file_open(&file, path, 0, UINT64_MAX, 2));
  CHECK(!xe_mapped_file_open(&file, path, 0, 1, (size_t)-1));

  /* What is written there is in the file, at the place asked for alone. */
  CHECK(xe_mapped_file_open(&file, path, 1, 65537, 3));
  memcpy(file.data, "abc", 3);
  memcpy(all + 65537, "abc", 3);
  xe_mapped_file_flush(&file);
  CHECK(xe_mapped_file_close(&file, 0));
  CHECK(xe_mapped_file_open(&file, path, 0, 0, 0));
  CHECK(file.size == LENGTH && !memcmp(file.data, all, LENGTH));
  CHECK(xe_mapped_file_close(&file, 0));

  /* Longer, with nothing in what is new, and cut again. */
  CHECK(xe_mapped_file_open(&file, path, 1, LENGTH - 1, 70001));
  CHECK(file.size == 70001 && *file.data == all[LENGTH - 1]);
  for (j = 1; j < file.size; ++j) CHECK(!file.data[j]);
  file.data[70000] = 9;
  CHECK(size_of(&plain) == LENGTH + 70000);
  CHECK(xe_mapped_file_close(&file, 100));
  CHECK(size_of(&plain) == 100);
  xe_host_file_close(&plain);
  CHECK(xe_host_remove_file(path));
  puts("PASS mapped files");
  return 0;
}
