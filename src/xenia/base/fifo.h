/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_FIFO_H_
#define XENIA_BASE_FIFO_H_

#include <type_traits>

#include "libretro/core_fifo.h"

namespace xe {

// The type of a libretro/core_fifo.h.
template <typename T>
class Fifo {
  static_assert(std::is_trivially_copyable_v<T>);
  static_assert(alignof(T) <= 8);

 public:
  Fifo() { xe_fifo_init(&fifo_, sizeof(T)); }
  ~Fifo() { xe_fifo_free(&fifo_); }
  Fifo(const Fifo&) = delete;
  Fifo& operator=(const Fifo&) = delete;

  uint32_t count() const { return fifo_.count; }
  // 0 is the first in.
  T& operator[](uint32_t index) const {
    return *static_cast<T*>(xe_fifo_at(&fifo_, index));
  }
  // False without memory for it.
  bool Push(const T& item) { return xe_fifo_push(&fifo_, &item); }
  // False if there is none.
  bool Pop(T* item) { return xe_fifo_pop(&fifo_, item); }
  void Remove(uint32_t index) { xe_fifo_remove(&fifo_, index); }
  // The index of the first that begins with |start|, or the count.
  template <typename Start>
  uint32_t Find(const Start& start) const {
    static_assert(sizeof(Start) <= sizeof(T));
    return xe_fifo_find(&fifo_, &start, sizeof(Start));
  }

 private:
  xe_fifo fifo_;
};

}  // namespace xe

#endif  // XENIA_BASE_FIFO_H_
