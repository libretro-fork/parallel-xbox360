#ifndef XENIA_LIBRETRO_CORE_VIDEO_ASPECT_H_
#define XENIA_LIBRETRO_CORE_VIDEO_ASPECT_H_

#include <stdint.h>

#include <retro_inline.h>

/* The shape of a picture the console's scaler shows @width by @height of a
 * display of @display_width by @display_height whose own shape is @x:@y, as
 * the smallest *@out_x to *@out_y. The size is the title's: a picture of
 * none has the display's shape. */
static INLINE void xe_video_aspect(uint32_t width, uint32_t height,
    uint32_t display_width, uint32_t display_height, uint32_t x, uint32_t y,
    uint32_t *out_x, uint32_t *out_y) {
  uint64_t across = (uint64_t)x * width * display_height;
  uint64_t down = (uint64_t)y * height * display_width;
  uint64_t a = across, b = down;
  if (!across || !down) {
    *out_x = x;
    *out_y = y;
    return;
  }
  while (b) {
    uint64_t rest = a % b;
    a = b;
    b = rest;
  }
  across /= a;
  down /= a;
  while ((across | down) > UINT32_MAX) {
    across >>= 1;
    down >>= 1;
  }
  *out_x = across ? (uint32_t)across : 1;
  *out_y = down ? (uint32_t)down : 1;
}

#endif
