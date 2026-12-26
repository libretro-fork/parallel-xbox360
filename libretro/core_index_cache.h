/* What the title's index buffers were converted to for the host in this frame,
 * so that drawing one again does not convert it again. Only large ones are
 * kept, so there are few: they are in one short table that is looked through.
 *
 * A write to guest memory drops what was made of it. It comes on any thread,
 * from a fault, and mostly to memory with no indices: that is told by a count
 * for each stretch of memory. A buffer written while it is being converted is
 * not kept. All of it is under the lock of whoever tells of writes. Nothing is
 * allocated. */
#ifndef XE_CORE_INDEX_CACHE_H
#define XE_CORE_INDEX_CACHE_H

#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

/* Of 4096 indices or more each. More are converted again. */
#define XE_INDEX_CACHE_ENTRIES 512
/* The user's result. */
#define XE_INDEX_CACHE_RESULT 40
/* Stretches of the 512 MB of physical memory. */
#define XE_INDEX_CACHE_STRETCH_LOG2 18
#define XE_INDEX_CACHE_STRETCH (1u << XE_INDEX_CACHE_STRETCH_LOG2)
#define XE_INDEX_CACHE_STRETCHES (0x20000000u >> XE_INDEX_CACHE_STRETCH_LOG2)

/* Zeroes are an empty one. */
typedef struct xe_index_cache {
  uint32_t count;
  /* What is being converted; no size if nothing is, or it was written. */
  uint32_t busy_start;
  uint32_t busy_size;
  uint64_t keys[XE_INDEX_CACHE_ENTRIES];
  uint32_t starts[XE_INDEX_CACHE_ENTRIES];
  uint32_t ends[XE_INDEX_CACHE_ENTRIES];
  unsigned char results[XE_INDEX_CACHE_ENTRIES][XE_INDEX_CACHE_RESULT];
  uint16_t stretches[XE_INDEX_CACHE_STRETCHES]; /* entries with a part in it */
} xe_index_cache;

static INLINE void xe_index_cache_clear(xe_index_cache *cache) {
  if (!cache->count) return;
  cache->count = 0;
  memset(cache->stretches, 0, sizeof(cache->stretches));
}

/* The result for the key, or null. */
static INLINE const void *xe_index_cache_find(const xe_index_cache *cache,
    uint64_t key) {
  uint32_t i;
  for (i = 0; i < cache->count; ++i)
    if (cache->keys[i] == key) return cache->results[i];
  return NULL;
}

/* Before the indices are read. */
static INLINE void xe_index_cache_begin(xe_index_cache *cache, uint32_t start,
    uint32_t size) {
  cache->busy_start = start;
  cache->busy_size = size;
}

static INLINE void xe_index_cache_tally(xe_index_cache *cache, uint32_t index,
    int change) {
  uint32_t at = cache->starts[index] >> XE_INDEX_CACHE_STRETCH_LOG2;
  const uint32_t last = (cache->ends[index] - 1) >> XE_INDEX_CACHE_STRETCH_LOG2;
  for (; at <= last; ++at)
    cache->stretches[at] = (uint16_t)(cache->stretches[at] + change);
}

/* After them, with a result or null for none. Keeps it if nothing was written
 * there since the beginning, the memory is all there and there is room. */
static INLINE bool xe_index_cache_end(xe_index_cache *cache, uint64_t key,
    const void *result) {
  const uint32_t start = cache->busy_start, size = cache->busy_size;
  const uint32_t index = cache->count;
  cache->busy_start = 0;
  cache->busy_size = 0;
  if (!result || !size || start >= 0x20000000u || size > 0x20000000u - start ||
      index == XE_INDEX_CACHE_ENTRIES)
    return false;
  cache->keys[index] = key;
  cache->starts[index] = start;
  cache->ends[index] = start + size;
  memcpy(cache->results[index], result, XE_INDEX_CACHE_RESULT);
  ++cache->count;
  xe_index_cache_tally(cache, index, 1);
  return true;
}

/* Memory from @start to before @end was written. Whether anything was made of
 * it. */
static INLINE bool xe_index_cache_written(xe_index_cache *cache,
    uint32_t start, uint32_t end) {
  uint32_t at = start >> XE_INDEX_CACHE_STRETCH_LOG2, last, i, count;
  if (start >= end || start >= 0x20000000u) return false;
  if (end > 0x20000000u) end = 0x20000000u;
  if (cache->busy_size && cache->busy_start < end &&
      (cache->busy_start >= start ||
       cache->busy_size > start - cache->busy_start))
    cache->busy_size = 0;
  if (!cache->count) return false;
  last = (end - 1) >> XE_INDEX_CACHE_STRETCH_LOG2;
  while (!cache->stretches[at])
    if (++at > last) return false;
  count = cache->count;
  for (i = 0; i < cache->count;) {
    if (cache->starts[i] >= end || cache->ends[i] <= start) {
      ++i;
      continue;
    }
    /* The last one takes its place. */
    xe_index_cache_tally(cache, i, -1);
    last = --cache->count;
    cache->keys[i] = cache->keys[last];
    cache->starts[i] = cache->starts[last];
    cache->ends[i] = cache->ends[last];
    if (i != last)
      memcpy(cache->results[i], cache->results[last], XE_INDEX_CACHE_RESULT);
  }
  return count != cache->count;
}

#endif
