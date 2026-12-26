/* Which render target has the newest contents of each tile of the EDRAM, in
 * runs of tiles that have the same owners. There are no gaps, and no two
 * neighbours are the same unless the user leaves them so. A run is where its
 * first tile is, and a bit for each tile says whether one starts there: every
 * step is a look at a word or two, and nothing is allocated. */
#ifndef XE_CORE_EDRAM_OWNERS_H
#define XE_CORE_EDRAM_OWNERS_H

#include <string.h>

#include <boolean.h>
#include <compat/intrinsics.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_EDRAM_TILES 2048

/* Keys of render targets, 0 for none. */
typedef struct xe_edram_owner {
  uint32_t latest;     /* it was drawn with last */
  uint32_t depth_bits; /* with the current depth bits */
  uint32_t host_unorm24, host_float24; /* with depth as the host has it */
} xe_edram_owner;

typedef struct xe_edram_run {
  uint32_t end; /* tile behind it */
  xe_edram_owner owner;
} xe_edram_run;

typedef struct xe_edram_owners {
  uint64_t starts[XE_EDRAM_TILES / 64];
  xe_edram_run runs[XE_EDRAM_TILES];
} xe_edram_owners;

/* All of it has this owner, or none for null. */
static INLINE void xe_edram_reset(xe_edram_owners *o,
    const xe_edram_owner *owner) {
  memset(o->starts, 0, sizeof(o->starts));
  o->starts[0] = 1;
  memset(&o->runs[0], 0, sizeof(o->runs[0]));
  if (owner) o->runs[0].owner = *owner;
  o->runs[0].end = XE_EDRAM_TILES;
}

/* The first tile of the run the tile is in. */
static INLINE uint32_t xe_edram_start(const xe_edram_owners *o, uint32_t tile) {
  uint32_t word = tile >> 6;
  uint64_t bits = o->starts[word] & (UINT64_MAX >> (63 - (tile & 63)));
  while (!bits) bits = o->starts[--word];
  return (word << 6) + 63 - (uint32_t)compat_clz_u64(bits);
}

/* A run starts at the tile afterwards, with the owners of the one it was in. */
static INLINE void xe_edram_split(xe_edram_owners *o, uint32_t tile) {
  const uint32_t start = xe_edram_start(o, tile);
  if (start == tile) return;
  o->runs[tile] = o->runs[start];
  o->runs[start].end = tile;
  o->starts[tile >> 6] |= (uint64_t)1 << (tile & 63);
}

/* The run that starts at the tile becomes a part of the one before it if they
 * have the same owners. */
static INLINE void xe_edram_join(xe_edram_owners *o, uint32_t tile) {
  uint32_t before;
  if (!tile || tile >= XE_EDRAM_TILES) return;
  before = xe_edram_start(o, tile - 1);
  if (memcmp(&o->runs[before].owner, &o->runs[tile].owner,
      sizeof(xe_edram_owner)))
    return;
  o->runs[before].end = o->runs[tile].end;
  o->starts[tile >> 6] &= ~((uint64_t)1 << (tile & 63));
}

#endif
