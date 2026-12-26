/* core_handle_pool.h against a list of who has which handle. */
#include "libretro/core_handle_pool.h"

#include <stdio.h>

#define CHECK(x)                                                     \
  do {                                                               \
    if (!(x)) {                                                      \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);           \
      return 1;                                                      \
    }                                                                \
  } while (0)

#define MOST 5000

static uint32_t random_state = 1;

static uint32_t next_random(uint32_t limit) {
  random_state = random_state * 1664525u + 1013904223u;
  return (random_state >> 8) % limit;
}

static uint64_t handle_of(uint32_t number) {
  return ((uint64_t)number << 32) + number * 7u + 1u;
}

int main(void) {
  static unsigned char taken[MOST];
  xe_handle_pool pool;
  uint32_t i, number, count = 0, out = 0;
  memset(&pool, 0, sizeof(pool));
  CHECK(!xe_handle_pool_take(&pool, &number));
  CHECK(!xe_handle_pool_give_back(&pool, 0));
  CHECK(!xe_handle_pool_reserve(&pool, XE_HANDLE_POOL_MOST + 1u));
  for (i = 0; i < 400000; ++i) {
    if (!next_random(1000) && count + 64 <= MOST) {
      uint32_t more;
      const xe_handle_pool_entry *entries;
      CHECK(xe_handle_pool_reserve(&pool, 64));
      entries = pool.entries;
      for (more = 0; more < 64; ++more) {
        CHECK(xe_handle_pool_put(&pool, handle_of(count)));
        ++count;
      }
      CHECK(entries == pool.entries && pool.count == count);
    }
    if ((i / 1000) % 2 ? next_random(3) : !next_random(3)) {
      const bool there = xe_handle_pool_take(&pool, &number);
      CHECK(there == (out < count));
      if (!there) continue;
      CHECK(number < count && !taken[number]);
      CHECK(xe_handle_pool_get(&pool, number) == handle_of(number));
      taken[number] = 1;
      ++out;
    } else if (count) {
      number = next_random(count);
      CHECK(xe_handle_pool_give_back(&pool, number) == (taken[number] != 0));
      if (taken[number]) --out;
      taken[number] = 0;
    }
  }
  CHECK(count > 1000);
  while (xe_handle_pool_take(&pool, &number)) {
    CHECK(!taken[number]);
    taken[number] = 1;
    ++out;
  }
  CHECK(out == count);
  /* What was given back last is what is taken first. */
  CHECK(xe_handle_pool_give_back(&pool, 3) &&
        xe_handle_pool_give_back(&pool, 9));
  CHECK(xe_handle_pool_take(&pool, &number) && number == 9);
  CHECK(xe_handle_pool_take(&pool, &number) && number == 3);
  xe_handle_pool_free(&pool);
  CHECK(!pool.count && !xe_handle_pool_take(&pool, &number));
  printf("PASS: %u handles taken and given back\n", (unsigned)count);
  return 0;
}
