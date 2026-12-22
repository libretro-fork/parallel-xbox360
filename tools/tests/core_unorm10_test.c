/* libretro/core_unorm10.h against the float conversion it replaces, for
 * every value, and its row walk against padded pitches. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_unorm10.h"

static int fail(const char *what, unsigned a, unsigned b) {
  printf("FAIL: %s (%u, %u)\n", what, a, b);
  return 1;
}

int main(void) {
  static uint8_t src[3 * 24], dst[3 * 20];
  unsigned v, x, y;
  for (v = 0; v < 1024; ++v) {
    unsigned want = (unsigned)((float)v * (255.0f / 1023.0f) + 0.5f);
    if (XE_UNORM10_TO_8(v) != want) return fail("value", v, want);
  }
  /* 5x3 pixels, 4 and 0 bytes of row padding; each channel its own ramp and
   * the two alpha bits set, which must not leak into anything. */
  memset(src, 0xa5, sizeof(src));
  memset(dst, 0x5a, sizeof(dst));
  for (y = 0; y < 3; ++y) for (x = 0; x < 5; ++x) {
    uint32_t r = (x * 211u + y * 97u) & 0x3ffu;
    uint32_t g = 1023u - r, b = (x == y) ? 1023u : x;
    uint32_t w = r | (g << 10) | (b << 20) | (3u << 30);
    uint8_t *p = src + y * 24 + x * 4;
    p[0] = (uint8_t)w; p[1] = (uint8_t)(w >> 8);
    p[2] = (uint8_t)(w >> 16); p[3] = (uint8_t)(w >> 24);
  }
  xe_unorm10_rows_to_rgba8(dst, 20, src, 24, 5, 3);
  for (y = 0; y < 3; ++y) for (x = 0; x < 5; ++x) {
    uint32_t r = (x * 211u + y * 97u) & 0x3ffu;
    uint32_t g = 1023u - r, b = (x == y) ? 1023u : x;
    const uint8_t *p = dst + y * 20 + x * 4;
    if (p[0] != XE_UNORM10_TO_8(r) || p[1] != XE_UNORM10_TO_8(g) ||
        p[2] != XE_UNORM10_TO_8(b) || p[3] != 0xff)
      return fail("pixel", x, y);
  }
  /* Narrower than the pitch: the rest of each row is left alone. */
  memset(dst, 0x5a, sizeof(dst));
  xe_unorm10_rows_to_rgba8(dst, 20, src, 24, 4, 3);
  for (y = 0; y < 3; ++y) for (x = 16; x < 20; ++x)
    if (dst[y * 20 + x] != 0x5a) return fail("padding", x, y);
  xe_unorm10_rows_to_rgba8(dst, 20, src, 24, 0, 3);
  xe_unorm10_rows_to_rgba8(dst, 20, src, 24, 5, 0);
  puts("PASS: 1024 values match the float conversion; rows, pitches, alpha and padding");
  return 0;
}
