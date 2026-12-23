#ifndef XENIA_LIBRETRO_CORE_NODE_POOL_H_
#define XENIA_LIBRETRO_CORE_NODE_POOL_H_

#include <stddef.h>

#include <retro_inline.h>

/* Blocks of a few fixed sizes kept for the next one who wants one of that
 * size, for containers that make a node per element and give them all back
 * between one job and the next. The first job fills the pool, and from then
 * on a node costs a pointer swap and no call to the allocator.
 *
 * The pool owns no memory of its own and does no locking: its user gets the
 * blocks from somewhere, sized by xe_node_pool_block_size so that blocks of
 * one class are interchangeable, and keeps a pool to one thread. */

#define XE_NODE_POOL_STEP 16
#define XE_NODE_POOL_CLASSES 16
#define XE_NODE_POOL_LARGEST (XE_NODE_POOL_STEP * XE_NODE_POOL_CLASSES)

typedef struct xe_node_pool {
  /* Each class's spare blocks, linked through their first word. */
  void *spare[XE_NODE_POOL_CLASSES];
} xe_node_pool;

static INLINE void xe_node_pool_init(xe_node_pool *pool) {
  int i;
  for (i = 0; i < XE_NODE_POOL_CLASSES; ++i) pool->spare[i] = NULL;
}

/* Whether blocks of @size are kept at all. */
static INLINE int xe_node_pool_pools(size_t size) {
  return size != 0 && size <= XE_NODE_POOL_LARGEST;
}

/* The size to get from the allocator for a block that will hold @size. */
static INLINE size_t xe_node_pool_block_size(size_t size) {
  return (size + XE_NODE_POOL_STEP - 1) / XE_NODE_POOL_STEP *
         XE_NODE_POOL_STEP;
}

/* A spare block for @size, or NULL when there is none or the size is not
 * kept. */
static INLINE void *xe_node_pool_take(xe_node_pool *pool, size_t size) {
  void **slot, *block;
  if (!xe_node_pool_pools(size)) return NULL;
  slot = &pool->spare[(size - 1) / XE_NODE_POOL_STEP];
  block = *slot;
  if (block) *slot = *(void **)block;
  return block;
}

/* Keeps @block, which holds @size, for later. Returns 0 when the size is
 * not kept and the block is the caller's to free. */
static INLINE int xe_node_pool_give(xe_node_pool *pool, void *block,
    size_t size) {
  void **slot;
  if (!xe_node_pool_pools(size)) return 0;
  slot = &pool->spare[(size - 1) / XE_NODE_POOL_STEP];
  *(void **)block = *slot;
  *slot = block;
  return 1;
}

/* Hands every spare block to @release and leaves the pool empty. */
static INLINE void xe_node_pool_drain(xe_node_pool *pool,
    void (*release)(void *block)) {
  int i;
  for (i = 0; i < XE_NODE_POOL_CLASSES; ++i) {
    void *block = pool->spare[i];
    pool->spare[i] = NULL;
    while (block) {
      void *next = *(void **)block;
      release(block);
      block = next;
    }
  }
}

#endif
