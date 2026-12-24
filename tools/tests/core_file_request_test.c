/* A title's file offsets, lengths and scattered reads
 * (libretro/core_file_request.h), and the names of its files. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_file_request.h"
#include "libretro/core_guest_path.h"

#define CHECK(x) do { if (!(x)) { \
  fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static void test_offsets(void) {
  CHECK(xe_file_read_offset(0, 77) == 0);
  CHECK(xe_file_read_offset(XE_FILE_AT_POSITION, 77) == 77);
  CHECK(xe_file_read_offset(XE_FILE_AT_END, 77) == 77);
  CHECK(xe_file_write_offset(0, 77, 500) == 0);
  CHECK(xe_file_write_offset(XE_FILE_AT_POSITION, 77, 500) == 77);
  CHECK(xe_file_write_offset(XE_FILE_AT_END, 77, 500) == 500);
  CHECK(xe_file_can_hold(0, UINT32_MAX) && !xe_file_can_hold(1, UINT32_MAX));
  CHECK(xe_file_can_hold(UINT32_MAX, 0));
  CHECK(!xe_file_can_hold((uint64_t)UINT32_MAX + 1, 0));
  CHECK(!xe_file_can_hold(XE_FILE_AT_POSITION, 16));
  CHECK(xe_file_guest_bytes(0xFFFFFFF0u, 100) == 16);
  CHECK(xe_file_guest_bytes(0xFFFFFFF0u, 16) == 16);
  CHECK(xe_file_guest_bytes(0, UINT32_MAX) == UINT32_MAX);
  CHECK(xe_file_guest_bytes(0x1000, UINT32_MAX) == 0xFFFFF000u);
}

static void test_scatter(void) {
  xe_file_scatter scatter;
  uint32_t segment, length;
  xe_file_scatter_begin(&scatter, 0x1000, 10000, 0);
  CHECK(xe_file_scatter_next(&scatter, &segment, &length));
  CHECK(segment == 0x1000 && length == 4096 && scatter.offset == 0);
  xe_file_scatter_add(&scatter, length, length);
  CHECK(xe_file_scatter_next(&scatter, &segment, &length));
  CHECK(segment == 0x1004 && length == 4096 && scatter.offset == 4096);
  xe_file_scatter_add(&scatter, length, length);
  CHECK(xe_file_scatter_next(&scatter, &segment, &length));
  CHECK(segment == 0x1008 && length == 10000 - 8192);
  xe_file_scatter_add(&scatter, length, length);
  CHECK(!xe_file_scatter_next(&scatter, &segment, &length));
  CHECK(scatter.done == 10000);

  /* The file ends inside the second page. */
  xe_file_scatter_begin(&scatter, 0x1000, 12288, 512);
  xe_file_scatter_next(&scatter, &segment, &length);
  xe_file_scatter_add(&scatter, length, length);
  xe_file_scatter_next(&scatter, &segment, &length);
  xe_file_scatter_add(&scatter, length, 100);
  CHECK(!xe_file_scatter_next(&scatter, &segment, &length));
  CHECK(scatter.done == 4196 && scatter.offset == 512 + 4196);

  xe_file_scatter_begin(&scatter, 0x1000, 0, 0);
  CHECK(!xe_file_scatter_next(&scatter, &segment, &length));
  xe_file_scatter_begin(&scatter, 0, 4096, 0);
  CHECK(!xe_file_scatter_next(&scatter, &segment, &length));
  /* An array of one address, at the end of the address space. */
  xe_file_scatter_begin(&scatter, 0xFFFFFFFCu, 8192, 0);
  CHECK(xe_file_scatter_next(&scatter, &segment, &length));
  CHECK(segment == 0xFFFFFFFCu);
  xe_file_scatter_add(&scatter, length, length);
  CHECK(!xe_file_scatter_next(&scatter, &segment, &length));
}

static void test_names(void) {
  static const char *good[] = {"a", "save.dat", "...", ".x", "..x", "a b"};
  static const char *bad[] = {"", ".", "..", "a\\b", "a/b", "..\\x", "c:x",
                              "\\", "/"};
  size_t i;
  for (i = 0; i < sizeof(good) / sizeof(*good); ++i)
    CHECK(xe_guest_path_is_name(good[i], strlen(good[i])));
  for (i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
    CHECK(!xe_guest_path_is_name(bad[i], strlen(bad[i])));
  CHECK(!xe_guest_path_is_name("a\0b", 3));
}

int main(void) {
  test_offsets();
  test_scatter();
  test_names();
  puts("PASS: file offsets, lengths, scattered reads and names");
  return 0;
}
