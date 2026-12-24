/* The shape of the picture the console's scaler shows. */
#include <stdio.h>
#include <stdlib.h>

#include "core_video_aspect.h"

#define CHECK(x) do { if (!(x)) { \
  fprintf(stderr, "FAIL %u: %s\n", (unsigned)__LINE__, #x); abort(); } } while (0)

static int is(uint32_t width, uint32_t height, uint32_t display_width,
    uint32_t display_height, uint32_t x, uint32_t y, uint32_t want_x,
    uint32_t want_y) {
  uint32_t out_x = 0, out_y = 0;
  xe_video_aspect(width, height, display_width, display_height, x, y,
      &out_x, &out_y);
  return out_x == want_x && out_y == want_y;
}

static uint32_t gcd(uint32_t a, uint32_t b) {
  while (b) {
    uint32_t rest = a % b;
    a = b;
    b = rest;
  }
  return a;
}

int main(void) {
  static const uint32_t widths[] = {1280, 640, 720, 848, 1024, 1920};
  static const uint32_t heights[] = {720, 480, 576, 768, 1080};
  uint32_t i, width, height, x, y, common;

  /* All of the display, a side of it, and more than it. */
  CHECK(is(1280, 720, 1280, 720, 16, 9, 16, 9));
  CHECK(is(960, 720, 1280, 720, 16, 9, 4, 3));
  CHECK(is(1280, 544, 1280, 720, 16, 9, 40, 17));
  CHECK(is(640, 480, 640, 480, 4, 3, 4, 3));
  CHECK(is(2560, 720, 1280, 720, 16, 9, 32, 9));

  /* A picture of nothing has the display's shape: the ratio was 0:0. */
  CHECK(is(0, 0, 1280, 720, 16, 9, 16, 9));
  CHECK(is(0, 720, 1280, 720, 16, 9, 16, 9));
  CHECK(is(1280, 0, 1280, 720, 16, 9, 16, 9));
  CHECK(is(1280, 720, 0, 0, 16, 9, 16, 9));

  /* The most a title can say, and numbers whose products need 64 bits. */
  CHECK(is(0xFFFF, 0xFFFF, 1280, 720, 16, 9, 1, 1));
  CHECK(is(0xFFFF, 1, 1920, 1080, 16, 9, 0xFFFF, 1));
  xe_video_aspect(0xFFFF, 0xFFFE, 0xFFFD, 0xFFFB, 0xFFFF, 0xFFFD, &x, &y);
  CHECK(x && y);

  /* Against the plain fraction. */
  for (i = 0; i < 30; ++i) {
    const uint32_t display_width = widths[i % 6];
    const uint32_t display_height = heights[i / 6];
    for (width = 1; width <= display_width; width += 37)
      for (height = 1; height <= display_height; height += 41) {
        x = 16 * width * (display_height / 4);
        y = 9 * height * (display_width / 4);
        common = gcd(x, y);
        CHECK(is(width, height, display_width, display_height, 16, 9,
            x / common, y / common));
      }
  }
  puts("PASS: the scaled picture's shape, of a size of nothing too");
  return 0;
}
