/* Draw state that is not part of Vulkan pipelines: against a command buffer
 * that only has what it was told. MSVC C89. */
#include "core_raster_state.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "raster state line %u\n", (unsigned)__LINE__); exit(1); } } while (0)
static uint32_t rng = 0x12345678u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static void apply(xe_raster_state *b, xe_raster_state s, unsigned set) {
  static const struct { unsigned bit; uint32_t mode, stencil; } parts[] = {
    {XE_RASTER_SET_TOPOLOGY, XE_RASTER_TOPOLOGY_MASK, 0},
    {XE_RASTER_SET_RESTART, XE_RASTER_RESTART, 0},
    {XE_RASTER_SET_CULL, XE_RASTER_CULL_MASK, 0},
    {XE_RASTER_SET_FRONT_FACE, XE_RASTER_CLOCKWISE, 0},
    {XE_RASTER_SET_DEPTH, XE_RASTER_DEPTH_WRITE | XE_RASTER_DEPTH_COMPARE_MASK, 0},
    {XE_RASTER_SET_STENCIL_TEST, XE_RASTER_STENCIL_TEST, 0},
    {XE_RASTER_SET_STENCIL_FRONT, 0, 0xfffu},
    {XE_RASTER_SET_STENCIL_BACK, 0, 0xfff000u}};
  unsigned i;
  for (i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i) {
    if (!(set & parts[i].bit)) continue;
    b->mode = (b->mode & ~parts[i].mode) | (s.mode & parts[i].mode);
    b->stencil = (b->stencil & ~parts[i].stencil) | (s.stencil & parts[i].stencil);
  }
}
int main(void) {
  xe_raster_state now = {0, 0}, buffer, want;
  unsigned i, j, set, known = 0, depth_stencil, commands = 0;
  for (depth_stencil = 0; depth_stencil < 2; ++depth_stencil) {
    known = 0;
    for (i = 0; i < 200000; ++i) {
      want.mode = rnd() & 0xfffu; want.stencil = rnd() & 0xffffffu;
      if (i % 3) { /* most draws are as the last, but for a little */
        want.mode = now.mode ^ (rnd() & rnd() & rnd() & 0xfffu);
        want.stencil = now.stencil ^ (rnd() & rnd() & rnd() & rnd() & 0xffffffu);
      }
      if (!(rnd() % 50)) { known = 0; buffer.mode = rnd(); buffer.stencil = rnd(); }
      set = xe_raster_state_set(&now, (int)known, want, (int)depth_stencil);
      known = 1;
      apply(&buffer, want, set);
      CHECK(!((buffer.mode ^ want.mode) & 0x7fu));
      if (depth_stencil) {
        CHECK(!((buffer.mode ^ want.mode) & 0xfffu));
        if (want.mode & XE_RASTER_STENCIL_TEST)
          CHECK(!((buffer.stencil ^ want.stencil) & 0xffffffu));
      } else CHECK(!(set & (XE_RASTER_SET_DEPTH | XE_RASTER_SET_STENCIL_TEST |
            XE_RASTER_SET_STENCIL_FRONT | XE_RASTER_SET_STENCIL_BACK)));
      for (j = 0; j < 8; ++j) commands += (set >> j) & 1;
      CHECK(!xe_raster_state_set(&now, 1, want, (int)depth_stencil));
    }
  }
  /* Nothing for the operations of a test that is off. */
  want.mode = 0; want.stencil = 1; xe_raster_state_set(&now, 1, want, 1);
  want.stencil = 2; CHECK(!xe_raster_state_set(&now, 1, want, 1));
  printf("PASS: raster state of 400000 draws in %u commands, and after pipelines with their own\n", commands);
  return 0;
}
