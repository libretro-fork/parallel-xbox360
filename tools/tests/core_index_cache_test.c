/* Converted index buffers against a plain list, with writes to memory. */
#include "libretro/core_index_cache.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define PLAIN 600

static xe_index_cache cache;
static struct { uint64_t key; uint32_t start, end; int live; } plain[PLAIN];
static uint32_t seed = 1;
static uint32_t rnd(uint32_t below) {
  seed = seed * 1103515245u + 12345u;
  return (seed >> 8) % below;
}

static void result_of(uint64_t key, unsigned char *result) {
  uint32_t i;
  for (i = 0; i < XE_INDEX_CACHE_RESULT; ++i) result[i] = (unsigned char)(key * 31 + i);
}

static bool write_plain(uint32_t start, uint32_t end) {
  uint32_t i;
  bool any = false;
  for (i = 0; i < PLAIN; ++i)
    if (plain[i].live && plain[i].start < end && plain[i].end > start) { plain[i].live = 0; any = true; }
  return any;
}

static void check_all(void) {
  uint32_t i, live = 0, sum = 0, spans = 0;
  unsigned char result[XE_INDEX_CACHE_RESULT];
  for (i = 0; i < PLAIN; ++i) {
    const void *found = xe_index_cache_find(&cache, plain[i].key);
    if (!plain[i].live) { CHECK(!plain[i].key || !found); continue; }
    ++live;
    spans += ((plain[i].end - 1) >> XE_INDEX_CACHE_STRETCH_LOG2) - (plain[i].start >> XE_INDEX_CACHE_STRETCH_LOG2) + 1;
    result_of(plain[i].key, result);
    CHECK(found && !memcmp(found, result, sizeof(result)));
  }
  for (i = 0; i < XE_INDEX_CACHE_STRETCHES; ++i) sum += cache.stretches[i];
  CHECK(live == cache.count && sum == spans);
}

int main(void) {
  unsigned char result[XE_INDEX_CACHE_RESULT];
  uint64_t key = 1;
  uint32_t step, i, full = 0, dropped = 0;
  for (step = 0; step < 30000; ++step) {
    const uint32_t what = rnd(100);
    const bool filling = step / 5000 % 2 != 0;
    /* Most in a few places, so that writes meet them; some at the very end.
     * All over the memory in the other turns, until there is no room. */
    uint32_t start = filling ? rnd(0x0FFF0000) * 2 : rnd(8) ? rnd(3000000) * 2 : 0x20000000u - 2 * (1 + rnd(200000));
    uint32_t size = 8192 + rnd(0x3FFFC - 8192);
    if (size > 0x20000000u - start) size = 0x20000000u - start;
    if (what < (filling ? 97u : 60u)) {
      const uint32_t during = rnd(20);
      for (i = 0; i < PLAIN && plain[i].live; ++i) {}
      CHECK(i < PLAIN);
      result_of(key, result);
      xe_index_cache_begin(&cache, start, size);
      if (during == 0) {
        /* Written while it is converted, at its first or last byte. */
        const uint32_t at = rnd(2) ? start : start + size - 1;
        CHECK(xe_index_cache_written(&cache, at, at + 1) == write_plain(at, at + 1));
        CHECK(!xe_index_cache_end(&cache, key, result));
        ++dropped;
      } else if (during == 1) {
        CHECK(!xe_index_cache_end(&cache, key, NULL));
      } else {
        /* Just beside it. */
        if (during == 2 && start) CHECK(xe_index_cache_written(&cache, start - 1, start) == write_plain(start - 1, start));
        if (during == 3 && start + size < 0x20000000u)
          CHECK(xe_index_cache_written(&cache, start + size, start + size + 1) == write_plain(start + size, start + size + 1));
        if (cache.count == XE_INDEX_CACHE_ENTRIES) {
          CHECK(!xe_index_cache_end(&cache, key, result)); ++full;
        } else {
          CHECK(xe_index_cache_end(&cache, key, result));
          plain[i].key = key; plain[i].start = start; plain[i].end = start + size; plain[i].live = 1;
        }
      }
      CHECK(!cache.busy_size);
      ++key;
    } else if (what < 99) {
      const uint32_t length = rnd(4) ? 1 + rnd(4096) : 1 + rnd(2000000);
      const uint32_t end = rnd(50) ? start + length : 0xFFFFFFFFu;
      CHECK(xe_index_cache_written(&cache, start, end) == write_plain(start, end));
    } else if (!rnd(5)) {
      xe_index_cache_clear(&cache);
      for (i = 0; i < PLAIN; ++i) plain[i].live = 0;
    }
    if (step % 16 == 0) check_all();
  }
  CHECK(full && dropped);
  CHECK(!xe_index_cache_written(&cache, 5, 5) && !xe_index_cache_written(&cache, 0x20000000u, 0xFFFFFFFFu));
  /* Not all of it in physical memory. */
  xe_index_cache_clear(&cache);
  result_of(key, result);
  xe_index_cache_begin(&cache, 0x1FFFF000u, 0x2000); CHECK(!xe_index_cache_end(&cache, key, result));
  xe_index_cache_begin(&cache, 0xFFFFF000u, 0x2000); CHECK(!xe_index_cache_end(&cache, key, result));
  CHECK(!cache.count);
  puts("converted indices: PASS");
  return 0;
}
