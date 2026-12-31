/* What the GPU registers a title writes have to be told to: found for whole
 * runs of them, so that what is written together is copied together.
 * MSVC C89. */
#ifndef XE_CORE_REGISTER_WRITES_H
#define XE_CORE_REGISTER_WRITES_H
#include <stdint.h>
#include <retro_inline.h>

/* Read when it is needed, or never. */
#define XE_REGISTER_PLAIN 0
/* A write does something by itself, so they are written one after another:
 * the scratch registers, COHER_STATUS_HOST and the gamma ramp's. */
#define XE_REGISTER_ACTS 1
/* Part of what the shaders get of the GPU's state: how vertices are counted,
 * tessellated and clipped. */
#define XE_REGISTER_SYSTEM 2
#define XE_REGISTER_FLOATS 3 /* 512 constants of four */
#define XE_REGISTER_FETCH 4 /* 32 fetch constants of six */
#define XE_REGISTER_FLAGS 5 /* the bool and loop constants */

#define XE_REGISTER_FLOATS_FIRST 0x4000u
#define XE_REGISTER_FETCH_FIRST 0x4800u

typedef struct xe_register_range
{
   uint16_t first, last, kind;
} xe_register_range;

/* All that are not plain, in their order. */
static const xe_register_range xe_register_ranges[] = {
   {0x0578, 0x057F, XE_REGISTER_ACTS}, /* SCRATCH_REG0 - 7 */
   {0x0A31, 0x0A31, XE_REGISTER_ACTS}, /* COHER_STATUS_HOST */
   {0x1922, 0x1925, XE_REGISTER_ACTS}, /* DC_LUT_RW_INDEX - 30_COLOR */
   {0x2100, 0x2102, XE_REGISTER_SYSTEM}, /* VGT_MAX_VTX_INDX - INDX_OFFSET */
   {0x21FB, 0x21FB, XE_REGISTER_SYSTEM}, /* VGT_DMA_SIZE */
   {0x2204, 0x2204, XE_REGISTER_SYSTEM}, /* PA_CL_CLIP_CNTL */
   {0x2286, 0x2287, XE_REGISTER_SYSTEM}, /* VGT_HOS_MAX, MIN_TESS_LEVEL */
   {0x2388, 0x239F, XE_REGISTER_SYSTEM}, /* PA_CL_UCP_0_X - 5_W */
   {0x4000, 0x47FF, XE_REGISTER_FLOATS},
   {0x4800, 0x48BF, XE_REGISTER_FETCH},
   {0x4900, 0x4927, XE_REGISTER_FLAGS}
};
#define XE_REGISTER_RANGES \
   (sizeof(xe_register_ranges) / sizeof(*xe_register_ranges))

/* How many of |count| from |first| on are of one kind, and that kind. */
static INLINE unsigned xe_register_run(unsigned first, unsigned count,
    int *kind)
{
   /* The constants are at the end, and most of what is written. */
   unsigned i = first >= XE_REGISTER_FLOATS_FIRST ? 8 : 0, run;
   while (i < XE_REGISTER_RANGES && first > xe_register_ranges[i].last) ++i;
   *kind = XE_REGISTER_PLAIN;
   if (i == XE_REGISTER_RANGES) return count;
   run = xe_register_ranges[i].first - first;
   if (first >= xe_register_ranges[i].first)
   {
      *kind = xe_register_ranges[i].kind;
      run = xe_register_ranges[i].last - first + 1;
   }
   return run < count ? run : count;
}

static INLINE int xe_register_kind(unsigned index)
{
   int kind;
   xe_register_run(index, 1, &kind);
   return kind;
}

/* Whether any of 256 constants from |first| on and before |end| is one the
 * shader reads, which has a bit for each. */
static INLINE int xe_constants_used(const uint64_t *used, unsigned first,
    unsigned end)
{
   while (first < end)
   {
      const unsigned next = (first | 63) + 1;
      uint64_t word = used[first >> 6] >> (first & 63);
      if (next > end) word &= ((uint64_t)1 << (end - first)) - 1;
      if (word) return 1;
      first = next;
   }
   return 0;
}

/* Of |count| registers from |start| on, counted from the first float constant's
 * on: 1 if the vertex shader reads any, which has the first 256 constants, and
 * 2 if the pixel shader does, which has the others. One that is written in part
 * is written. */
static INLINE unsigned xe_constants_written(const uint64_t *vertex,
    const uint64_t *pixel, unsigned start, unsigned count)
{
   const unsigned first = start >> 2;
   unsigned end = (start + count + 3) >> 2, found = 0;
   if (!count) return 0;
   if (end > 512) end = 512;
   if (first < 256 && xe_constants_used(vertex, first, end < 256 ? end : 256))
      found |= 1;
   if (end > 256 && xe_constants_used(pixel, first > 256 ? first - 256 : 0,
         end - 256)) found |= 2;
   return found;
}

#endif
