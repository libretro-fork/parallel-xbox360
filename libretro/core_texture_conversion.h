/* What a guest texture fetch does to a sample after its signs are applied, and
 * to the level of detail, worked out once for a texture and not by each fetch
 * of it: fixed point to the guest's 16 fraction bits, integer formats, narrow
 * point sampled components and the exponents of the fetch constant all are
 *   abs(result) * (result < 0 ? roundEven(x * scale) : x * scale).
 * MSVC C89. */
#ifndef XE_CORE_TEXTURE_CONVERSION_H
#define XE_CORE_TEXTURE_CONVERSION_H
#include <stdint.h>
#include <string.h>
#include "../third_party/libretro-common/include/retro_inline.h"
/* As the shaders load it, four vectors of a constant buffer. */
typedef struct xe_texture_conversion {
   float scale[4];
   float result[4];
   /* Of the horizontal gradients, of the vertical ones, the explicit level, and
    * the bias of an implicit one. */
   float lod[4];
   /* For components with the unsigned biased sign, h = 2^(w - 1) of
    *   (x * (2 * h - 1) - h) / (h - 1),
    * negative if that is not to go below -1. With 1 it is 2 * x - 1, also for
    * an unknown width, and with 0 x - 1, for integers of a bit. */
   float half[4];
} xe_texture_conversion;
#define XE_TEXTURE_CONVERSION_ACTIVE UINT32_C(0x3FFFFFF)
#define XE_TEXTURE_CONVERSION_NORMALIZED UINT32_C(0x1000000)
#define XE_TEXTURE_CONVERSION_POINT UINT32_C(0x4000000)
/* The exponent bias, and those of the level of detail. */
#define XE_TEXTURE_CONVERSION_WORD3 UINT32_C(0x0007E000)
#define XE_TEXTURE_CONVERSION_WORD4 UINT32_C(0xFFFFF000)
static INLINE float xe_texture_conversion_power(int exponent)
{
   uint32_t bits = (uint32_t)(exponent + 127) << 23;
   float value;
   memcpy(&value, &bits, sizeof(value));
   return value;
}
/* 2^(n / 32), from -512 up, for what the level of detail bias is in. */
static INLINE float xe_texture_conversion_root(int n)
{
   static const float roots[32] = {
      1.000000000e+00f, 1.021897149e+00f, 1.044273782e+00f, 1.067140401e+00f,
      1.090507733e+00f, 1.114386743e+00f, 1.138788635e+00f, 1.163724859e+00f,
      1.189207115e+00f, 1.215247360e+00f, 1.241857812e+00f, 1.269050957e+00f,
      1.296839555e+00f, 1.325236643e+00f, 1.354255547e+00f, 1.383909882e+00f,
      1.414213562e+00f, 1.445180807e+00f, 1.476826146e+00f, 1.509164428e+00f,
      1.542210825e+00f, 1.575980845e+00f, 1.610490332e+00f, 1.645755478e+00f,
      1.681792831e+00f, 1.718619298e+00f, 1.756252160e+00f, 1.794709075e+00f,
      1.834008086e+00f, 1.874167634e+00f, 1.915206561e+00f, 1.957144124e+00f};
   n += 512;
   return roots[n & 31] * xe_texture_conversion_power(n / 32 - 16);
}
/* @bits are those of TextureCache::GetIntegerScaleBits, the rest is from the
 * words 3 and 4 of the fetch constant. */
static INLINE void xe_texture_conversion_set(xe_texture_conversion *out,
      uint32_t bits, uint32_t word3, uint32_t word4)
{
   unsigned i;
   /* Signed fields, without a shift of a negative value. */
   int exponent = (int)((word3 >> 13) & 63);
   int lod = (int)((word4 >> 12) & 1023);
   int horizontal = (int)((word4 >> 22) & 31), vertical = (int)(word4 >> 27);
   float factor, root;
   if (exponent > 31) exponent -= 64;
   if (lod > 511) lod -= 1024;
   if (horizontal > 15) horizontal -= 32;
   if (vertical > 15) vertical -= 32;
   factor = xe_texture_conversion_power(exponent);
   for (i = 0; i < 4; ++i) {
      unsigned field = (unsigned)(bits >> (i * 6)) & 63, width = field & 15;
      unsigned sign = field >> 4, shift;
      float scale = 1.0f, result = 1.0f;
      int round = 0;
      if (!(bits & XE_TEXTURE_CONVERSION_ACTIVE)) {
         /* Not a fixed point format. */
      } else if (bits & XE_TEXTURE_CONVERSION_NORMALIZED) {
         if (!sign) {
            round = 1;
            if (width) {
               /* n of n / (2^w - 1) to n * (2^w + 1) / 2^(2w), for the widths
                * of 4 to 7 that GetIntegerScaleBits has here. */
               float power = (float)(2u << width);
               scale = power - 1.0f;
               result = (power + 1.0f) / (power * power);
            } else {
               scale = 65536.0f;
               result = 1.0f / 65536.0f;
            }
         }
      } else {
         /* 2^w - 1, or 2^(w - 1) - 1 with a sign. That is 0 for one bit with
          * the biased sign, where it is in half. */
         shift = width + 1 - (sign == 1 || sign == 2 ? 1 : 0);
         if (shift) scale = (float)((UINT32_C(1) << shift) - 1);
         round = (bits & XE_TEXTURE_CONVERSION_POINT) != 0;
      }
      out->half[i] = (float)(1u << width);
      if (sign == 2) {
         if (bits & XE_TEXTURE_CONVERSION_NORMALIZED) out->half[i] = -out->half[i];
         else if (!width) out->half[i] = 0.0f;
      }
      out->scale[i] = scale;
      out->result[i] = round ? -(result * factor) : result * factor;
   }
   root = xe_texture_conversion_root(lod);
   out->lod[0] = root * xe_texture_conversion_power(horizontal);
   out->lod[1] = root * xe_texture_conversion_power(vertical);
   out->lod[2] = (float)lod / 32.0f;
   out->lod[3] = out->lod[2] + (float)(horizontal > vertical ? horizontal : vertical);
}
/* How many of the 32 a draw needs in its constants: up to its last texture. */
static INLINE unsigned xe_texture_conversion_count(uint32_t used_textures)
{
   unsigned count = 0;
   while (used_textures) { ++count; used_textures >>= 1; }
   return count;
}
#endif
