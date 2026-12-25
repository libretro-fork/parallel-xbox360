/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_POOLED_CONTAINERS_H_
#define XENIA_BASE_POOLED_CONTAINERS_H_

// Node containers whose nodes wait in a per-thread pool
// (libretro/core_node_pool.h) between uses. For tables that are filled and
// emptied over and over on one thread, as the assemblers' label tables are
// for every function compiled: once the thread has filled its largest, they
// allocate nothing.

#include <cstddef>
#include <list>
#include <new>
#include <unordered_map>
#include <unordered_set>

#include "libretro/core_node_pool.h"
#include "xenia/base/thread_object.h"

namespace xe {
namespace pooled {

// A thread's spare nodes, given back to the allocator when the thread ends.
struct NodePool {
  xe_node_pool pool;
  bool ended = false;

  NodePool() { xe_node_pool_init(&pool); }
  ~NodePool() {
    xe_node_pool_drain(&pool, [](void* block) { ::operator delete(block); });
    ended = true;
  }

  static NodePool& OfThisThread() { return xe::ThreadObject<NodePool>(); }
};

// Blocks small enough for the pool come from and go back to the thread's:
// nodes, and the bucket lists of tables made anew.
// Larger ones go to the allocator, as does anything a container frees after
// its thread's pool has been taken down.
template <typename T>
struct NodeAllocator {
  using value_type = T;

  NodeAllocator() = default;
  template <typename U>
  NodeAllocator(const NodeAllocator<U>&) {}

  static bool Pooled(std::size_t count) {
    return alignof(T) <= alignof(std::max_align_t) &&
           count <= XE_NODE_POOL_LARGEST / sizeof(T) &&
           xe_node_pool_pools(count * sizeof(T));
  }

  T* allocate(std::size_t count) {
    if (Pooled(count)) {
      const std::size_t size = count * sizeof(T);
      void* block = xe_node_pool_take(&NodePool::OfThisThread().pool, size);
      if (!block) {
        block = ::operator new(xe_node_pool_block_size(size));
      }
      return static_cast<T*>(block);
    }
    if (count > std::size_t(-1) / sizeof(T)) {
      throw std::bad_alloc();
    }
    return static_cast<T*>(::operator new(count * sizeof(T)));
  }

  void deallocate(T* block, std::size_t count) {
    if (Pooled(count)) {
      NodePool& pool = NodePool::OfThisThread();
      if (!pool.ended &&
          xe_node_pool_give(&pool.pool, block, count * sizeof(T))) {
        return;
      }
    }
    ::operator delete(block);
  }

  template <typename U>
  bool operator==(const NodeAllocator<U>&) const {
    return true;
  }
  template <typename U>
  bool operator!=(const NodeAllocator<U>&) const {
    return false;
  }
};

template <typename Key>
using UnorderedSet = std::unordered_set<Key, std::hash<Key>,
                                        std::equal_to<Key>, NodeAllocator<Key>>;
template <typename Key, typename Value>
using UnorderedMap =
    std::unordered_map<Key, Value, std::hash<Key>, std::equal_to<Key>,
                       NodeAllocator<std::pair<const Key, Value>>>;
template <typename Key, typename Value>
using UnorderedMultimap =
    std::unordered_multimap<Key, Value, std::hash<Key>, std::equal_to<Key>,
                            NodeAllocator<std::pair<const Key, Value>>>;
template <typename T>
using List = std::list<T, NodeAllocator<T>>;

}  // namespace pooled
}  // namespace xe

#endif  // XENIA_BASE_POOLED_CONTAINERS_H_
