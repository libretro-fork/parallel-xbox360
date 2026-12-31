/* Copies with bytes turned round and past the caches, against one byte at a
 * time, from and to every place in a line and next to pages that are not
 * there. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_byte_copy.h"
#include "libretro/core_host_memory.h"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
  } while (0)
#define ROOM 40000

typedef void (*swap_fn)(void *to, const void *from, size_t count);
static unsigned char in[ROOM], out[ROOM], expected[ROOM];

static void test_swap(swap_fn swap, size_t size) {
  size_t at, to, count, i;
  for (at = 0; at < 33; at += 1 + at / 4)
    for (to = 0; to < 33; to += 1 + to / 5)
      for (count = 0; count < 150; count += count < 40 ? 1 : 13) {
        memset(out, 0xEE, 2000);
        memset(expected, 0xEE, 2000);
        for (i = 0; i < count * size; ++i)
          expected[to + i] = in[at + (i ^ (size - 1))];
        swap(out + to, in + at, count);
        CHECK(!memcmp(out, expected, 2000));
        /* In its own place. */
        memcpy(out + to, in + at, count * size);
        swap(out + to, out + to, count);
        CHECK(!memcmp(out, expected, 2000));
      }
}

int main(void) {
  static const size_t sizes[] = {0, 1, 63, 64, 65, 255, 256, 257, 319, 4096,
      8192, 16383, 16384, 16385, 16448, 33000};
  const size_t page = xe_host_page_size();
  unsigned char *pages;
  size_t i, at, to;
  for (i = 0; i < ROOM; ++i) in[i] = (unsigned char)(i * 167 + (i >> 8));
  test_swap(xe_copy_swap16, 2);
  test_swap(xe_copy_swap32, 4);
  test_swap(xe_copy_swap64, 8);

  for (i = 0; i < sizeof(sizes) / sizeof(*sizes); ++i)
    for (at = 0; at < 65; at += 13)
      for (to = 0; to < 65; to += to ? 9 : 1) {
        memset(out, 0xEE, ROOM);
        memset(expected, 0xEE, ROOM);
        memcpy(expected + to, in + at, sizes[i]);
        xe_copy_streamed(out + to, in + at, sizes[i]);
        CHECK(!memcmp(out, expected, ROOM));
      }

  /* Nothing outside is looked at. */
  pages = (unsigned char *)xe_host_memory_allocate(NULL, page * 6,
      XE_HOST_PAGE_NONE);
  CHECK(pages && xe_host_memory_protect(pages + page, page,
      XE_HOST_PAGE_WRITE) && xe_host_memory_protect(pages + page * 3, page,
      XE_HOST_PAGE_WRITE));
  for (i = 0; i <= page; i += 8 + i / 16 * 8) {
    unsigned char *const from = pages + page, *const dest = pages + page * 3;
    memcpy(from + page - i, in, i);
    xe_copy_swap64(dest + page - i, from + page - i, i / 8);
    xe_copy_swap32(dest, from + page - i, i / 4);
    xe_copy_swap16(dest, from, i / 2);
    xe_copy_streamed(dest + page - i, from + page - i, i);
    CHECK(!memcmp(dest + page - i, in, i));
  }
  CHECK(xe_host_memory_release(pages, page * 6));
  puts("PASS byte copies");
  return 0;
}
