/* libretro/core_node_pool.h: spare blocks kept by size. */
#include <stdio.h>
#include <stdlib.h>

#include "libretro/core_node_pool.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static unsigned long released;
static void release(void *block) {
  ++released;
  free(block);
}

int main(void) {
  xe_node_pool pool;
  void *a, *b, *c;
  size_t size;

  xe_node_pool_init(&pool);
  /* What is kept: 1 byte to the largest, in steps the blocks are sized by. */
  CHECK(!xe_node_pool_pools(0));
  CHECK(xe_node_pool_pools(1) && xe_node_pool_pools(XE_NODE_POOL_LARGEST));
  CHECK(!xe_node_pool_pools(XE_NODE_POOL_LARGEST + 1));
  CHECK(xe_node_pool_block_size(1) == 16);
  CHECK(xe_node_pool_block_size(16) == 16);
  CHECK(xe_node_pool_block_size(17) == 32);
  CHECK(xe_node_pool_block_size(XE_NODE_POOL_LARGEST) == XE_NODE_POOL_LARGEST);

  /* Nothing to take from an empty pool, or for a size that is not kept. */
  CHECK(!xe_node_pool_take(&pool, 24));
  CHECK(!xe_node_pool_take(&pool, 0));
  CHECK(!xe_node_pool_take(&pool, 4096));
  a = malloc(4096);
  CHECK(!xe_node_pool_give(&pool, a, 4096));
  free(a);

  /* Given back, a block is the next one taken for its class, last in
   * first out, and for any size of that class. */
  a = malloc(xe_node_pool_block_size(24));
  b = malloc(xe_node_pool_block_size(24));
  c = malloc(xe_node_pool_block_size(40));
  CHECK(xe_node_pool_give(&pool, a, 24));
  CHECK(xe_node_pool_give(&pool, b, 24));
  CHECK(xe_node_pool_give(&pool, c, 40));
  CHECK(xe_node_pool_take(&pool, 17) == b);
  CHECK(xe_node_pool_take(&pool, 32) == a);
  CHECK(!xe_node_pool_take(&pool, 24));
  /* A class has its own blocks only. */
  CHECK(!xe_node_pool_take(&pool, 16));
  CHECK(!xe_node_pool_take(&pool, 64));
  CHECK(xe_node_pool_take(&pool, 48) == c);
  CHECK(!xe_node_pool_take(&pool, 48));

  /* Every class at once, then all of it handed back to the allocator. */
  CHECK(xe_node_pool_give(&pool, a, 24));
  CHECK(xe_node_pool_give(&pool, b, 24));
  CHECK(xe_node_pool_give(&pool, c, 40));
  for (size = 1; size <= XE_NODE_POOL_LARGEST; size += 5)
    CHECK(xe_node_pool_give(&pool, malloc(xe_node_pool_block_size(size)),
                            size));
  xe_node_pool_drain(&pool, release);
  CHECK(released == 3 + (XE_NODE_POOL_LARGEST + 4) / 5);
  for (size = 1; size <= XE_NODE_POOL_LARGEST; ++size)
    if (xe_node_pool_take(&pool, size)) {
      printf("FAIL: a drained pool still had a block\n");
      ++failures;
      break;
    }
  xe_node_pool_drain(&pool, release);
  CHECK(released == 3 + (XE_NODE_POOL_LARGEST + 4) / 5);

  if (failures) return 1;
  printf("PASS: spare blocks kept and handed out by size class\n");
  return 0;
}
