/* What Vulkan 1.3 sets for a draw, where it was part of the pipeline, as two
 * words: pipelines that differ only in this are one. MSVC C89. */
#ifndef XE_CORE_RASTER_STATE_H
#define XE_CORE_RASTER_STATE_H
#include <stdint.h>
#include <retro_inline.h>
/* mode: topology in bits 0 to 2, restart 3, cull front 4 and back 5, clockwise
 * 6, depth write 7, depth compare 8 to 10, stencil test 11.
 * stencil: fail, pass, depth fail and compare of front, and then of back, with
 * 3 bits each. */
typedef struct xe_raster_state {
  uint32_t mode, stencil;
} xe_raster_state;
#define XE_RASTER_TOPOLOGY_MASK 0x007u
#define XE_RASTER_RESTART 0x008u
#define XE_RASTER_CULL_SHIFT 4
#define XE_RASTER_CULL_MASK 0x030u
#define XE_RASTER_CLOCKWISE 0x040u
#define XE_RASTER_DEPTH_WRITE 0x080u
#define XE_RASTER_DEPTH_COMPARE_SHIFT 8
#define XE_RASTER_DEPTH_COMPARE_MASK 0x700u
#define XE_RASTER_STENCIL_TEST 0x800u
#define XE_RASTER_DEPTH_STENCIL_MASK 0xf80u
/* Each a command, or two. */
enum {
  XE_RASTER_SET_TOPOLOGY = 1, XE_RASTER_SET_RESTART = 2, XE_RASTER_SET_CULL = 4,
  XE_RASTER_SET_FRONT_FACE = 8, XE_RASTER_SET_DEPTH = 16,
  XE_RASTER_SET_STENCIL_TEST = 32, XE_RASTER_SET_STENCIL_FRONT = 64,
  XE_RASTER_SET_STENCIL_BACK = 128
};
/* What to set for a draw. @now is what the command buffer has, unless it is not
 * @known, and is updated. Without the @depth_stencil part that is left alone. */
static INLINE unsigned xe_raster_state_set(xe_raster_state *now, int known,
    xe_raster_state want, int depth_stencil) {
  unsigned set = 0;
  uint32_t mode, stencil;
  /* Not looked at without the test. */
  if (known && !(want.mode & XE_RASTER_STENCIL_TEST)) want.stencil = now->stencil;
  mode = known ? now->mode ^ want.mode : 0xffffffffu;
  stencil = known ? now->stencil ^ want.stencil : 0xffffffffu;
  if (mode & XE_RASTER_TOPOLOGY_MASK) set |= XE_RASTER_SET_TOPOLOGY;
  if (mode & XE_RASTER_RESTART) set |= XE_RASTER_SET_RESTART;
  if (mode & XE_RASTER_CULL_MASK) set |= XE_RASTER_SET_CULL;
  if (mode & XE_RASTER_CLOCKWISE) set |= XE_RASTER_SET_FRONT_FACE;
  if (depth_stencil) {
    if (mode & (XE_RASTER_DEPTH_WRITE | XE_RASTER_DEPTH_COMPARE_MASK))
      set |= XE_RASTER_SET_DEPTH;
    if (mode & XE_RASTER_STENCIL_TEST) set |= XE_RASTER_SET_STENCIL_TEST;
    if (stencil & 0xfffu) set |= XE_RASTER_SET_STENCIL_FRONT;
    if (stencil & 0xfff000u) set |= XE_RASTER_SET_STENCIL_BACK;
  }
  *now = want;
  return set;
}
#endif
