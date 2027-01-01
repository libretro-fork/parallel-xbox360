/* Resolve watch handoff. Any thread marks, without waiting, and the GPU thread
 * takes what was marked into a bitmap of its own and arms that. A mark is in
 * one of both, or in the next one taken. The owner stays at one address: the
 * cursor points into it. */
#ifndef XE_CORE_RESOLVE_REARM_H
#define XE_CORE_RESOLVE_REARM_H
#include <retro_atomic.h>
#include "core_memexport.h"
#define XE_RESOLVE_REARM_WORDS (XE_MEMEXPORT_PAGE_COUNT / 64)
typedef struct xe_resolve_rearm {
  retro_atomic_64_t pending[XE_RESOLVE_REARM_WORDS];
  retro_atomic_64_t touched[XE_RESOLVE_REARM_WORDS / 64]; /* a bit for each */
  xe_memexport_map taken;
  int borrowed;
} xe_resolve_rearm;
/* Cold init or reset after callback unregister/drain; invalidates all leases. */
static INLINE void xe_resolve_rearm_reset(xe_resolve_rearm *s) {
  uint32_t i;
  for (i = 0; i < XE_RESOLVE_REARM_WORDS; ++i) retro_atomic_64_init(&s->pending[i], 0);
  for (i = 0; i < XE_RESOLVE_REARM_WORDS / 64; ++i) retro_atomic_64_init(&s->touched[i], 0);
  xe_memexport_reset(&s->taken);
  s->borrowed = 0;
}
/* Union at guest-page granularity. No bound depends on the number of owners,
 * duplicates or pending ranges: the map covers the entire physical aperture. */
static INLINE int xe_resolve_rearm_mark(xe_resolve_rearm *s, uint32_t base, uint32_t size) {
  uint32_t first, last, i;
  if (!size || base >= XE_MEMEXPORT_BUFFER_SIZE) return 0;
  if (size > XE_MEMEXPORT_BUFFER_SIZE - base) size = XE_MEMEXPORT_BUFFER_SIZE - base;
  first = base >> 12; last = (base + size - 1) >> 12;
  for (i = first >> 6; i <= (last >> 6); ++i) {
    retro_atomic_fetch_or_64(&s->pending[i], (int64_t)xe_memexport_mask(i, first, last));
    retro_atomic_fetch_or_64(&s->touched[i >> 6], (int64_t)(UINT64_C(1) << (i & 63)));
  }
  return 1;
}
/* 0 if nothing was marked. The cursor borrows what was until finish/reset. A
 * second begin while borrowed is rejected without mutation. */
static INLINE int xe_resolve_rearm_begin(xe_resolve_rearm *s, xe_memexport_cursor *cursor) {
  xe_memexport_map *const map = &s->taken;
  uint32_t i;
  if (s->borrowed) return 0;
  for (i = 0; i < XE_RESOLVE_REARM_WORDS / 64; ++i) {
    uint64_t touched;
    if (!retro_atomic_load_relaxed_64(&s->touched[i])) continue;
    touched = (uint64_t)retro_atomic_exchange_64(&s->touched[i], 0);
    for (; touched; touched &= touched - 1) {
      const uint32_t word = (i << 6) + compat_ctz_u64(touched);
      const uint64_t pages = (uint64_t)retro_atomic_exchange_64(&s->pending[word], 0);
      if (!pages) continue; /* taken with an earlier mark's */
      map->words[word] = pages;
      if (!map->any) map->first = word << 6;
      map->last = (word << 6) + 63;
      map->any = 1;
    }
  }
  if (!map->any) return 0;
  s->borrowed = 1;
  return xe_memexport_window(map, 0, XE_MEMEXPORT_BUFFER_SIZE, cursor);
}
/* Clears only the touched word interval; the others are zero. */
static INLINE void xe_resolve_rearm_finish(xe_resolve_rearm *s) {
  xe_memexport_map *const map = &s->taken;
  if (!s->borrowed) return;
  memset(map->words + (map->first >> 6), 0,
      (size_t)((map->last >> 6) - (map->first >> 6) + 1) * sizeof(map->words[0]));
  map->first = XE_MEMEXPORT_PAGE_COUNT; map->last = 0; map->any = 0;
  s->borrowed = 0;
}
#ifdef __cplusplus
struct xe_resolve_rearm_storage : xe_resolve_rearm {
  xe_resolve_rearm_storage() { xe_resolve_rearm_reset(this); }
  xe_resolve_rearm_storage(const xe_resolve_rearm_storage&) = delete;
  xe_resolve_rearm_storage& operator=(const xe_resolve_rearm_storage&) = delete;
};
#endif
#endif
