/* What a title's render targets look like, however many of each there are. A
 * render target takes the EDRAM over from another, so what a transfer between
 * two needs is known as soon as both of their shapes are. MSVC C89. */
#ifndef XE_CORE_EDRAM_SHAPES_H
#define XE_CORE_EDRAM_SHAPES_H
#include <stdint.h>
#include <retro_inline.h>
/* Samples in bits 0 and 1, the format in 2 to 5, depth in 6, and 7 for one
 * that is not scaled with the resolution. */
#define XE_EDRAM_SHAPES 256
#define XE_EDRAM_SHAPE(samples, format, depth, native) \
  ((uint32_t)(samples) | ((uint32_t)(format) << 2) | \
   ((uint32_t)(depth) << 6) | ((uint32_t)(native) << 7))
#define XE_EDRAM_SHAPE_SAMPLES(shape) ((shape) & 3u)
#define XE_EDRAM_SHAPE_FORMAT(shape) (((shape) >> 2) & 15u)
#define XE_EDRAM_SHAPE_DEPTH(shape) (((shape) >> 6) & 1u)
#define XE_EDRAM_SHAPE_NATIVE(shape) (((shape) >> 7) & 1u)

typedef struct xe_edram_shapes {
  uint32_t seen[XE_EDRAM_SHAPES / 32];
} xe_edram_shapes;

/* Transfers to one shape from one. */
typedef void (*xe_edram_pair)(void *opaque, uint32_t to, uint32_t from);

/* Gives each pair that is there with the shape and was not without it, once,
 * the shape with itself too. False, with none, if it was there. */
static INLINE int xe_edram_shapes_add(xe_edram_shapes *shapes, uint32_t shape,
    xe_edram_pair pair, void *opaque) {
  uint32_t other;
  if (shape >= XE_EDRAM_SHAPES ||
      (shapes->seen[shape >> 5] & ((uint32_t)1 << (shape & 31)))) return 0;
  shapes->seen[shape >> 5] |= (uint32_t)1 << (shape & 31);
  for (other = 0; other < XE_EDRAM_SHAPES; ++other) {
    if (!(shapes->seen[other >> 5] & ((uint32_t)1 << (other & 31)))) continue;
    pair(opaque, shape, other);
    if (other != shape) pair(opaque, other, shape);
  }
  return 1;
}
#endif
