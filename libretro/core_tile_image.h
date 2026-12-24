#ifndef XENIA_LIBRETRO_CORE_TILE_IMAGE_H_
#define XENIA_LIBRETRO_CORE_TILE_IMAGE_H_

#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

/* A gamer picture or a title's icon in a texture of the title's, whose row
 * length and height are the title's numbers. */

/* The bytes of a texture with rows of @stride bytes and @rows of them that a
 * picture of @width by @height covers, from the first to the last. */
static INLINE uint64_t xe_tile_bytes(uint32_t stride, uint32_t rows,
    uint32_t width, uint32_t height) {
  uint32_t columns = stride / 4 < width ? stride / 4 : width;
  if (rows > height) rows = height;
  if (!columns || !rows) return 0;
  return (uint64_t)(rows - 1) * stride + (uint64_t)columns * 4;
}

/* Writes the picture @rgba there as ARGB. What does not fit is left out, and
 * what it does not cover is left alone. */
static INLINE void xe_tile_write_argb(uint8_t *out, uint32_t stride,
    uint32_t rows, const uint8_t *rgba, uint32_t width, uint32_t height) {
  uint32_t columns = stride / 4 < width ? stride / 4 : width;
  uint32_t x, y;
  if (rows > height) rows = height;
  for (y = 0; y < rows; ++y) {
    uint8_t *to = out + (size_t)y * stride;
    const uint8_t *from = rgba + (size_t)y * width * 4;
    for (x = 0; x < columns; ++x, to += 4, from += 4) {
      to[0] = from[3];
      to[1] = from[0];
      to[2] = from[1];
      to[3] = from[2];
    }
  }
}

#endif
