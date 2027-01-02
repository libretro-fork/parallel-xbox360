/* The conversion of a texture as one scale against the steps of the guest, and
 * the names shared between fetches. C89. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "libretro/core_texture_conversion.h"
#include "libretro/core_texture_uniforms.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %u: %s\n", (unsigned)__LINE__, #x); exit(1); } } while (0)
/* A store to memory rounds to a float also where registers are wider. */
static float stored(double value) { volatile float out = (float)value; return out; }
static float even(float value)
{
   double low = floor((double)value), part = (double)value - low;
   return (float)(low + (part > .5 || (part == .5 && fmod(low, 2) != 0)));
}
static float steps(float x, unsigned field, unsigned normalized, unsigned point, int exponent)
{
   unsigned width = field & 15, sign = field >> 4;
   if (normalized) {
      if (!sign) {
         if (width) {
            float power = (float)(2u << width);
            x = even(stored((double)x * (power - 1)));
            x = stored((double)stored((double)x * (power + 1)) / (power * power));
         }
         x = stored((double)even(stored((double)x * 65536)) / 65536);
      }
   } else {
      unsigned shift = width + 1 - (sign == 1 || sign == 2 ? 1 : 0);
      if (shift) x = stored((double)x * ((1u << shift) - 1));
      if (point) x = even(x);
   }
   return stored(ldexp((double)x, exponent));
}
static float once(const xe_texture_conversion *c, unsigned lane, float x)
{
   x = stored((double)x * c->scale[lane]);
   if (c->result[lane] < 0) x = even(x);
   return stored((double)x * fabs((double)c->result[lane]));
}
int main(void)
{
   xe_texture_conversion c;
   xe_texture_uniforms shared;
   unsigned field, normalized, point, lane, i, count = 0;
   int exponent, n;
   uint32_t ids[XE_TEXTURE_UNIFORMS_IDS];
   for (normalized = 0; normalized < 2; ++normalized) for (point = 0; point < 2; ++point)
   for (field = 0; field < 48; ++field) for (exponent = -32; exponent < 32; ++exponent) {
      uint32_t bits = (normalized << 24) | (point << 26), word3 = ((uint32_t)exponent & 63) << 13;
      unsigned other = normalized ? 16 : 7;
      /* As GetIntegerScaleBits has it: see there for the widths. */
      if (normalized && field < 16 && field && (!point || field < 3 || field > 6)) continue;
      if (!field && !normalized) continue;
      for (lane = 0; lane < 4; ++lane) bits |= (uint32_t)(lane == 2 ? other : field) << (lane * 6);
      xe_texture_conversion_set(&c, bits, word3 | UINT32_C(0xFFF81FFF), 0);
      for (lane = 0; lane < 4; ++lane) for (i = 0; i <= 512; ++i) {
         unsigned f = lane == 2 ? other : field;
         float x = (float)i / 512.0f, want = steps(x, f, normalized, point, exponent);
         float got = once(&c, lane, x);
         if (got != want) { fprintf(stderr, "field %u normalized %u point %u exponent %d x %g: %.9g, not %.9g\n", f, normalized, point, exponent, (double)x, (double)got, (double)want); return 1; }
         ++count;
      }
      for (lane = 0; lane < 4; ++lane) {
         unsigned f = lane == 2 ? other : field, width = f & 15;
         float want = (float)(1u << width);
         if (f >> 4 == 2) { if (normalized) want = -want; else if (!width) want = 0; }
         CHECK(c.half[lane] == want);
      }
   }
   /* Not fixed point: only the exponent, also of a point sampled one. */
   xe_texture_conversion_set(&c, XE_TEXTURE_CONVERSION_POINT, 2u << 13, 0);
   for (lane = 0; lane < 4; ++lane) CHECK(c.scale[lane] == 1 && c.result[lane] == 4 && c.half[lane] == 1);
   CHECK(c.lod[0] == 1 && c.lod[1] == 1 && !c.lod[2] && !c.lod[3]);
   for (n = -512; n < 512; ++n) for (i = 0; i < 32; ++i) {
      int h = (int)i - 16, v = 15 - (int)((i * 7) & 31), larger = h > v ? h : v;
      double want;
      xe_texture_conversion_set(&c, 0, 0, (((uint32_t)n & 1023) << 12) | (((uint32_t)h & 31) << 22) | (((uint32_t)v & 31) << 27) | 0xFFF);
      want = pow(2.0, n / 32.0 + h); CHECK(fabs(c.lod[0] - want) <= want * 1.2e-7);
      want = pow(2.0, n / 32.0 + v); CHECK(fabs(c.lod[1] - want) <= want * 1.2e-7);
      CHECK(c.lod[2] == (float)n / 32.0f && c.lod[3] == (float)n / 32.0f + (float)larger);
   }
   CHECK(xe_texture_conversion_count(0) == 0 && xe_texture_conversion_count(1) == 1);
   CHECK(xe_texture_conversion_count(0x21) == 6 && xe_texture_conversion_count(UINT32_C(0x80000000)) == 32);
   shared.count = 0;
   for (i = 0; i < XE_TEXTURE_UNIFORMS_CAPACITY + 3; ++i) {
      uint32_t key = xe_texture_uniforms_key(i % 5, i % 32, i);
      const uint32_t *found;
      CHECK(!xe_texture_uniforms_find(&shared, key));
      for (lane = 0; lane < XE_TEXTURE_UNIFORMS_IDS; ++lane) ids[lane] = i * 10 + lane + 1;
      xe_texture_uniforms_add(&shared, key, ids, 3);
      found = xe_texture_uniforms_find(&shared, key);
      if (i >= XE_TEXTURE_UNIFORMS_CAPACITY) { CHECK(!found); continue; }
      CHECK(found && found[0] == i * 10 + 1 && found[2] == i * 10 + 3 && !found[3]);
   }
   CHECK(xe_texture_uniforms_key(1, 2, 3) != xe_texture_uniforms_key(2, 2, 3));
   CHECK(xe_texture_uniforms_key(1, 2, 3) != xe_texture_uniforms_key(1, 3, 3));
   CHECK(xe_texture_uniforms_key(4, 31, 0) != xe_texture_uniforms_key(4, 31, 1));
   shared.count = 0;
   CHECK(!xe_texture_uniforms_find(&shared, xe_texture_uniforms_key(0, 0, 0)));
   printf("PASS: %u texture conversions, levels of detail and shared names\n", count);
   return 0;
}
