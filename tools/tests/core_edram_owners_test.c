/* The owners of the EDRAM against a list of each tile's, claimed as the render
 * target cache does. */
#include "libretro/core_edram_owners.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static xe_edram_owners o;
static xe_edram_owner plain[XE_EDRAM_TILES];
static uint32_t seed = 1;
static uint32_t rnd(uint32_t below) {
  seed = seed * 1103515245u + 12345u;
  return (seed >> 8) % below;
}
static int same(const xe_edram_owner *a, const xe_edram_owner *b) { return !memcmp(a, b, sizeof(*a)); }

static uint32_t check_all(void) {
  uint32_t tile, i, runs = 0, bits = 0;
  for (tile = 0; tile < XE_EDRAM_TILES; tile = o.runs[tile].end) {
    CHECK(o.runs[tile].end > tile && o.runs[tile].end <= XE_EDRAM_TILES);
    CHECK(!tile || !same(&plain[tile - 1], &plain[tile]));
    for (i = tile; i < o.runs[tile].end; ++i)
      CHECK(same(&plain[i], &o.runs[tile].owner) && xe_edram_start(&o, i) == tile);
    ++runs;
  }
  for (i = 0; i < XE_EDRAM_TILES; ++i) bits += (uint32_t)(o.starts[i >> 6] >> (i & 63)) & 1;
  CHECK(bits == runs);
  return runs;
}

static void claim(uint32_t first, uint32_t end, uint32_t key, uint32_t which) {
  uint32_t tile = xe_edram_start(&o, first), i;
  while (tile < end) {
    uint32_t next = o.runs[tile].end;
    xe_edram_owner *owner = &o.runs[tile].owner;
    if (owner->latest == key && (!(which & 1) || owner->depth_bits == key)) { tile = next; continue; }
    if (tile < first) { xe_edram_split(&o, first); tile = first; }
    if (next > end) { xe_edram_split(&o, end); next = end; }
    owner = &o.runs[tile].owner;
    CHECK(o.runs[tile].end == next && same(owner, &plain[tile]));
    owner->latest = key;
    if (which & 1) owner->depth_bits = key;
    if (which & 2) owner->host_unorm24 = key;
    if (which & 4) owner->host_float24 = key;
    for (i = tile; i < next; ++i) plain[i] = *owner;
    xe_edram_join(&o, next);
    xe_edram_join(&o, tile);
    tile = next;
  }
}

int main(void) {
  uint32_t step, most = 0, least = XE_EDRAM_TILES, i;
  xe_edram_owner owner;
  xe_edram_reset(&o, NULL);
  CHECK(check_all() == 1);
  for (step = 0; step < 100000; ++step) {
    const uint32_t first = rnd(4) ? rnd(XE_EDRAM_TILES) : rnd(33) * 64 % XE_EDRAM_TILES;
    uint32_t end = first + 1 + rnd(rnd(9) ? 60 : XE_EDRAM_TILES), runs;
    if (end > XE_EDRAM_TILES) end = rnd(2) ? XE_EDRAM_TILES : first + 1;
    claim(first, end, 1 + rnd(6), rnd(8));
    if (step % 7 && step > 1000) continue;
    runs = check_all();
    if (runs > most) most = runs;
    if (step > 1000 && runs < least) least = runs;
  }
  CHECK(most > 100 && least < 20);
  owner.latest = 9; owner.depth_bits = 8; owner.host_unorm24 = 7; owner.host_float24 = 6;
  xe_edram_reset(&o, &owner);
  for (i = 0; i < XE_EDRAM_TILES; ++i) plain[i] = owner;
  CHECK(check_all() == 1);
  /* A run for each tile. */
  for (i = 0; i < XE_EDRAM_TILES; ++i) claim(i, i + 1, 1 + (i & 1), 1);
  CHECK(check_all() == XE_EDRAM_TILES);
  claim(0, XE_EDRAM_TILES, 5, 7);
  CHECK(check_all() == 1);
  puts("owners of the EDRAM: PASS");
  return 0;
}
