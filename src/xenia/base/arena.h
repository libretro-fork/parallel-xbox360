/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_ARENA_H_
#define XENIA_BASE_ARENA_H_

#include <cstddef>
#include <cstdint>
#include <new>
#include <vector>

#include "xenia/base/literals.h"

#include "libretro/core_arena.h"

namespace xe {

using namespace xe::literals;

// The storage and its rules are the C module's (core_arena.h); this gives
// it a lifetime and typed allocation.
class Arena {
 public:
  explicit Arena(size_t chunk_size = 8_MiB) {
    xe_arena_init(&arena_, chunk_size);
  }
  ~Arena() { xe_arena_close(&arena_); }
  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;

  void Reset() { xe_arena_reset(&arena_); }
  void DebugFill() { xe_arena_debug_fill(&arena_); }

  // align is a power of 2 and not greater than a chunk's alignment, 16.
  void* Alloc(size_t size, size_t align) {
    void* p = xe_arena_alloc(&arena_, size, align);
    if (!p) {
      throw std::bad_alloc();
    }
    return p;
  }
  template <typename T>
  T* Alloc() {
    return reinterpret_cast<T*>(Alloc(sizeof(T), alignof(T)));
  }
  // When rewinding aligned allocations, any padding that was applied during
  // allocation will be leaked
  void Rewind(size_t size) { xe_arena_rewind(&arena_, size); }

  template <typename T>
  void CloneContents(std::vector<T>* buffer) {
    buffer->resize(xe_arena_size(&arena_) / sizeof(T));
    xe_arena_copy(&arena_, buffer->data(), buffer->size() * sizeof(T));
  }

 private:
  xe_arena arena_;
};

}  // namespace xe

#endif  // XENIA_BASE_ARENA_H_
