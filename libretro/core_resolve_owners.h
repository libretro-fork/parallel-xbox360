/* Bounded resolve-owner registry. One thread, the GPU's, adds rows, changes
 * them and lets them go. Any other may look one up at the same time and change
 * its state, which is one word with the submission it is of in it: what was
 * meant for a row's earlier use fails. Rows do not move, and the index is made
 * again beside the one in use. No heap allocation or callback is used here. */
#ifndef XE_CORE_RESOLVE_OWNERS_H
#define XE_CORE_RESOLVE_OWNERS_H
#include <stdint.h>
#include <string.h>
#include <compat/intrinsics.h>
#include "core_resolve_readback.h"
#define XE_RESOLVE_OWNER_CAPACITY 4096
#define XE_RESOLVE_OWNER_BUCKETS 8192
#define XE_RESOLVE_OWNER_NONE UINT16_MAX
/* In the low bits of a state, below the submission. */
enum {
  XE_RESOLVE_COPYABLE = 1,
  XE_RESOLVE_IN_RAM = 2,
  XE_RESOLVE_CLIP_FIRST = 4, /* only its own bytes of the first page */
  XE_RESOLVE_CLIP_LAST = 8,
  XE_RESOLVE_READ = 16, /* the CPU looked at it */
  XE_RESOLVE_STATE_BITS = 8
};
typedef struct xe_resolve_owner_state {
  uint32_t address, length; /* the GPU thread's, as is the frame */
  uint32_t frame;
  retro_atomic_64_t state;
} xe_resolve_owner_state;
static INLINE uint64_t xe_resolve_state_make(uint64_t submission, uint32_t flags) {
  return submission << XE_RESOLVE_STATE_BITS | flags;
}
static INLINE uint64_t xe_resolve_state_submission(uint64_t state) {
  return state >> XE_RESOLVE_STATE_BITS;
}
static INLINE uint64_t xe_resolve_state_load(const xe_resolve_owner_state *row) {
  return (uint64_t)retro_atomic_load_acquire_64(&row->state);
}
/* The GPU thread's. Returns what was there. */
static INLINE uint64_t xe_resolve_state_replace(xe_resolve_owner_state *row, uint64_t state) {
  return (uint64_t)retro_atomic_exchange_64(&row->state, (int64_t)state);
}
/* Adds flags for as long as the row is of @state's submission. 0 if it is not. */
static INLINE int xe_resolve_state_add(xe_resolve_owner_state *row, uint64_t state, uint32_t flags) {
  for (;;) {
    const uint64_t now = xe_resolve_state_load(row);
    if (xe_resolve_state_submission(now) != xe_resolve_state_submission(state)) return 0;
    if ((now & flags) == flags ||
        retro_atomic_cas_64(&row->state, (int64_t)now, (int64_t)(now | flags))) return 1;
  }
}
typedef struct xe_resolve_owners {
  xe_resolve_owner_state rows[XE_RESOLVE_OWNER_CAPACITY];
  retro_atomic_64_t keys[XE_RESOLVE_OWNER_CAPACITY];
  uint64_t occupied[XE_RESOLVE_OWNER_CAPACITY / 64];
  retro_atomic_int_t buckets[2][XE_RESOLVE_OWNER_BUCKETS];
  retro_atomic_int_t generation; /* which of the two, and how often it changed */
  uint16_t next_free[XE_RESOLVE_OWNER_CAPACITY];
  uint32_t ages[XE_RESOLVE_OWNER_CAPACITY];
  uint32_t count;
  uint16_t free_head;
} xe_resolve_owners;
static INLINE void xe_resolve_owners_reset(xe_resolve_owners *s) {
  uint32_t i;
  for (i = 0; i < XE_RESOLVE_OWNER_BUCKETS; ++i) {
    retro_atomic_int_init(&s->buckets[0][i], XE_RESOLVE_OWNER_NONE);
    retro_atomic_int_init(&s->buckets[1][i], XE_RESOLVE_OWNER_NONE);
  }
  retro_atomic_int_init(&s->generation, 0);
  memset(s->occupied, 0, sizeof(s->occupied));
  for (i = 0; i + 1 < XE_RESOLVE_OWNER_CAPACITY; ++i) s->next_free[i] = (uint16_t)(i + 1);
  s->next_free[XE_RESOLVE_OWNER_CAPACITY - 1] = XE_RESOLVE_OWNER_NONE;
  s->free_head = 0; s->count = 0;
}
static INLINE uint32_t xe_resolve_owner_bucket(uint64_t key) {
  key ^= key >> 32; key *= UINT64_C(0xd6e8feb86659fd93); key ^= key >> 32;
  return (uint32_t)key & (XE_RESOLVE_OWNER_BUCKETS - 1);
}
static INLINE uint64_t xe_resolve_owners_key(const xe_resolve_owners *s, uint32_t id) {
  return (uint64_t)retro_atomic_load_acquire_64(&s->keys[id]);
}
/* Where @key is or would go in an index, which is at most half full. One that
 * is being made again under the reader can lack empty ones, hence the count. */
static INLINE uint32_t xe_resolve_owners_bucket(const xe_resolve_owners *s,
    const retro_atomic_int_t *buckets, uint64_t key, uint16_t *id) {
  uint32_t bucket = xe_resolve_owner_bucket(key), tries = XE_RESOLVE_OWNER_BUCKETS;
  do {
    *id = (uint16_t)retro_atomic_load_acquire_int(&buckets[bucket]);
    if (*id == XE_RESOLVE_OWNER_NONE || xe_resolve_owners_key(s, *id) == key) return bucket;
    bucket = (bucket + 1) & (XE_RESOLVE_OWNER_BUCKETS - 1);
  } while (--tries);
  *id = XE_RESOLVE_OWNER_NONE;
  return bucket;
}
/* Any thread. */
static INLINE uint16_t xe_resolve_owners_find_id(const xe_resolve_owners *s, uint64_t key) {
  int generation = retro_atomic_load_acquire_int(&s->generation);
  for (;;) {
    uint16_t id;
    int now;
    xe_resolve_owners_bucket(s, s->buckets[generation & 1], key, &id);
    now = retro_atomic_load_acquire_int(&s->generation);
    if (id != XE_RESOLVE_OWNER_NONE || now == generation) return id;
    generation = now;
  }
}
static INLINE xe_resolve_owner_state *xe_resolve_owners_find(xe_resolve_owners *s, uint64_t key) {
  uint16_t id = xe_resolve_owners_find_id(s, key);
  return id == XE_RESOLVE_OWNER_NONE ? NULL : s->rows + id;
}
/* Existing rows retain their address and contents. New rows start zeroed. */
static INLINE xe_resolve_owner_state *xe_resolve_owners_get(xe_resolve_owners *s, uint64_t key) {
  retro_atomic_int_t *const buckets =
      s->buckets[retro_atomic_load_relaxed_int(&s->generation) & 1];
  uint16_t id;
  const uint32_t bucket = xe_resolve_owners_bucket(s, buckets, key, &id);
  if (id != XE_RESOLVE_OWNER_NONE) return s->rows + id;
  id = s->free_head;
  if (id == XE_RESOLVE_OWNER_NONE) return NULL;
  s->free_head = s->next_free[id];
  s->occupied[id >> 6] |= UINT64_C(1) << (id & 63); ++s->count;
  s->rows[id].address = s->rows[id].length = s->rows[id].frame = 0;
  xe_resolve_state_replace(s->rows + id, 0);
  retro_atomic_store_release_64(&s->keys[id], (int64_t)key);
  retro_atomic_store_release_int(&buckets[bucket], id);
  return s->rows + id;
}
static INLINE uint32_t xe_resolve_owners_next(const xe_resolve_owners *s, uint32_t first);
/* Takes rows out, which the index has until it is made again. */
static INLINE void xe_resolve_owners_drop(xe_resolve_owners *s, uint32_t id) {
  s->occupied[id >> 6] &= ~(UINT64_C(1) << (id & 63));
  s->next_free[id] = s->free_head; s->free_head = (uint16_t)id; --s->count;
}
static INLINE void xe_resolve_owners_reindex(xe_resolve_owners *s) {
  const int generation = retro_atomic_load_relaxed_int(&s->generation) + 1;
  retro_atomic_int_t *const buckets = s->buckets[generation & 1];
  uint32_t i;
  for (i = 0; i < XE_RESOLVE_OWNER_BUCKETS; ++i)
    retro_atomic_store_relaxed_int(&buckets[i], XE_RESOLVE_OWNER_NONE);
  for (i = xe_resolve_owners_next(s, 0); i < XE_RESOLVE_OWNER_CAPACITY; i = xe_resolve_owners_next(s, i + 1)) {
    uint32_t bucket = xe_resolve_owner_bucket(xe_resolve_owners_key(s, i));
    while (retro_atomic_load_relaxed_int(&buckets[bucket]) != XE_RESOLVE_OWNER_NONE)
      bucket = (bucket + 1) & (XE_RESOLVE_OWNER_BUCKETS - 1);
    retro_atomic_store_release_int(&buckets[bucket], (int)i);
  }
  retro_atomic_exchange_int(&s->generation, generation);
}
static INLINE void xe_resolve_owners_erase(xe_resolve_owners *s, uint32_t id) {
  if (id >= XE_RESOLVE_OWNER_CAPACITY || !(s->occupied[id >> 6] & (UINT64_C(1) << (id & 63)))) return;
  xe_resolve_owners_drop(s, id);
  xe_resolve_owners_reindex(s);
}
/* Borrow live row IDs in ascending storage order. Erase may change index links
 * but does not move any other row or disturb this iteration order. */
static INLINE uint32_t xe_resolve_owners_next(const xe_resolve_owners *s, uint32_t first) {
  uint32_t word;
  uint64_t bits;
  if (first >= XE_RESOLVE_OWNER_CAPACITY) return XE_RESOLVE_OWNER_CAPACITY;
  word = first >> 6; bits = s->occupied[word] & (UINT64_MAX << (first & 63));
  while (!bits) {
    if (++word == XE_RESOLVE_OWNER_CAPACITY / 64) return XE_RESOLVE_OWNER_CAPACITY;
    bits = s->occupied[word];
  }
  return (word << 6) + compat_ctz_u64(bits);
}
static INLINE void xe_resolve_age_swap(uint32_t *a, uint32_t *b) {
  uint32_t t = *a; *a = *b; *b = t;
}
static INLINE void xe_resolve_age_sift(uint32_t *a, uint32_t size, uint32_t root) {
  while (root < size / 2) {
    uint32_t child = root * 2 + 1;
    if (child + 1 < size && a[child] < a[child + 1]) ++child;
    if (a[root] >= a[child]) return;
    xe_resolve_age_swap(a + root, a + child); root = child;
  }
}
static INLINE void xe_resolve_age_heapsort(uint32_t *a, uint32_t size) {
  uint32_t i;
  for (i = size / 2; i; --i) xe_resolve_age_sift(a, size, i - 1);
  for (i = size; i > 1; --i) { xe_resolve_age_swap(a, a + i - 1); xe_resolve_age_sift(a, i - 1, 0); }
}
/* In-place unsigned selection. Three-way partition handles ties; a bounded
 * depth falls back to allocation-free heapsort for adversarial pivots. */
static INLINE uint32_t xe_resolve_age_select(uint32_t *a, uint32_t count, uint32_t rank) {
  uint32_t left = 0, right = count, depth = 0, n = count;
  if (!count || count > XE_RESOLVE_OWNER_CAPACITY || rank >= count) return 0;
  while (n >>= 1) depth += 2;
  while (right - left > 16) {
    uint32_t x = a[left], y = a[left + (right - left) / 2], z = a[right - 1];
    uint32_t pivot, low = left, scan = left, high = right;
    if (!depth--) { xe_resolve_age_heapsort(a + left, right - left); return a[rank]; }
    if (x > y) { uint32_t t = x; x = y; y = t; }
    if (y > z) y = z;
    pivot = x > y ? x : y;
    while (scan < high) {
      if (a[scan] < pivot) { xe_resolve_age_swap(a + scan, a + low); ++low; ++scan; }
      else if (a[scan] > pivot) { --high; xe_resolve_age_swap(a + scan, a + high); }
      else ++scan;
    }
    if (rank < low) right = low;
    else if (rank >= high) left = high;
    else return pivot;
  }
  for (n = left + 1; n < right; ++n) {
    uint32_t value = a[n], at = n;
    while (at > left && a[at - 1] > value) { a[at] = a[at - 1]; --at; }
    a[at] = value;
  }
  return a[rank];
}
/* Pruning drops copied/unowned edges, then (only if still full) every row at or
 * above the unsigned 75th percentile age. At least a quarter becomes reusable.
 * Snapshot ages into retained scratch because selection reorders its input. */
static INLINE void xe_resolve_owners_prune(xe_resolve_owners *s,
    const xe_resolve_readback *pages, uint32_t frame) {
  uint32_t id, count = 0, min_age;
  for (id = xe_resolve_owners_next(s, 0); id < XE_RESOLVE_OWNER_CAPACITY; id = xe_resolve_owners_next(s, id + 1)) {
    const xe_resolve_owner_state *row = s->rows + id;
    uint32_t first, last;
    if (!xe_resolve_page_window(row->address, row->length, &first, &last) ||
        (xe_resolve_state_load(row) & XE_RESOLVE_IN_RAM) ||
        (xe_resolve_owner_load(pages, first) != xe_resolve_owners_key(s, id) &&
         xe_resolve_owner_load(pages, last) != xe_resolve_owners_key(s, id))) xe_resolve_owners_drop(s, id);
  }
  if (s->count < XE_RESOLVE_OWNER_CAPACITY) { xe_resolve_owners_reindex(s); return; }
  for (id = xe_resolve_owners_next(s, 0); id < XE_RESOLVE_OWNER_CAPACITY; id = xe_resolve_owners_next(s, id + 1))
    s->ages[count++] = frame - s->rows[id].frame;
  min_age = xe_resolve_age_select(s->ages, count, count * 3 / 4);
  for (id = xe_resolve_owners_next(s, 0); id < XE_RESOLVE_OWNER_CAPACITY; id = xe_resolve_owners_next(s, id + 1))
    if (frame - s->rows[id].frame >= min_age) xe_resolve_owners_drop(s, id);
  xe_resolve_owners_reindex(s);
}
#ifdef __cplusplus
struct xe_resolve_owners_storage : xe_resolve_owners {
  xe_resolve_owners_storage() { xe_resolve_owners_reset(this); }
  xe_resolve_owners_storage(const xe_resolve_owners_storage&) = delete;
  xe_resolve_owners_storage& operator=(const xe_resolve_owners_storage&) = delete;
};
#endif
#endif
