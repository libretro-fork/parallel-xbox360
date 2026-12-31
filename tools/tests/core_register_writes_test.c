/* Runs of registers and the constants a shader reads, against one at a
 * time. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_register_writes.h"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
  } while (0)
#define COUNT 0x5003u

static unsigned next_random(void) {
  static uint32_t state = 1;
  state = state * 1664525 + 1013904223;
  return state >> 8;
}

int main(void) {
  static unsigned char kinds[COUNT];
  uint64_t vertex[4], pixel[4];
  unsigned i, n;
  for (n = 0; n < XE_REGISTER_RANGES; ++n) {
    CHECK(!n || xe_register_ranges[n].first > xe_register_ranges[n - 1].last);
    for (i = xe_register_ranges[n].first; i <= xe_register_ranges[n].last; ++i)
      kinds[i] = (unsigned char)xe_register_ranges[n].kind;
  }
  for (i = 0; i < COUNT; ++i) CHECK(xe_register_kind(i) == kinds[i]);
  for (n = 0; n < 20000; ++n) {
    unsigned at = next_random() % COUNT, left = next_random() % 3000 + 1;
    if (left > COUNT - at) left = COUNT - at;
    while (left) {
      int kind;
      const unsigned run = xe_register_run(at, left, &kind);
      CHECK(run && run <= left);
      for (i = 0; i < run; ++i) CHECK(kinds[at + i] == kind);
      at += run;
      left -= run;
    }
  }

  for (n = 0; n < 40000; ++n) {
    unsigned start = next_random() % 2048, count = next_random() %
        (n & 1 ? 9 : 2049), expected = 0;
    if (count > 2048 - start) count = 2048 - start;
    memset(vertex, 0, sizeof(vertex));
    memset(pixel, 0, sizeof(pixel));
    /* Few are read, so that it matters which. */
    for (i = next_random() % 4; i; --i) {
      const unsigned bit = next_random() % 256;
      if (next_random() & 1) vertex[bit >> 6] |= (uint64_t)1 << (bit & 63);
      else pixel[bit >> 6] |= (uint64_t)1 << (bit & 63);
    }
    for (i = start; i < start + count; ++i) {
      const unsigned bit = (i >> 2) & 255;
      if ((i < 1024 ? vertex : pixel)[bit >> 6] >> (bit & 63) & 1)
        expected |= i < 1024 ? 1 : 2;
    }
    CHECK(xe_constants_written(vertex, pixel, start, count) == expected);
  }
  puts("PASS register writes");
  return 0;
}
