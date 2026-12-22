#ifndef XENIA_LIBRETRO_CORE_UNORM10_H_
#define XENIA_LIBRETRO_CORE_UNORM10_H_

#include <stddef.h>

#include <retro_inline.h>
#include <stdint.h>

/* 10 bits to 8 as Direct3D rounds it (unorm to float to unorm), without the
 * float: the same for every one of the 1024 values. */
#define XE_UNORM10_TO_8(v) ((uint8_t)(((v) * 1021u + 2048u) >> 12))

/* @height rows of @width R10G10B10A2 pixels (little-endian words, red in the
 * low bits) to R8G8B8A8 bytes with opaque alpha. Rows are @src_pitch and
 * @dst_pitch bytes apart. @dst is only written, one whole pixel at a time
 * and in order, so it may be write-combined memory. */
static INLINE void xe_unorm10_rows_to_rgba8(void *dst, size_t dst_pitch,
    const void *src, size_t src_pitch, unsigned width, unsigned height) {
  unsigned x, y;
  for (y = 0; y < height; ++y) {
    const uint8_t *in = (const uint8_t *)src + (size_t)y * src_pitch;
    uint8_t *out = (uint8_t *)dst + (size_t)y * dst_pitch;
    for (x = 0; x < width; ++x, in += 4, out += 4) {
      uint32_t v = (uint32_t)in[0] | ((uint32_t)in[1] << 8) |
          ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
      out[0] = XE_UNORM10_TO_8(v & 0x3ffu);
      out[1] = XE_UNORM10_TO_8((v >> 10) & 0x3ffu);
      out[2] = XE_UNORM10_TO_8((v >> 20) & 0x3ffu);
      out[3] = 0xff;
    }
  }
}

#endif
