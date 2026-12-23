/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_BLOCKING_IO_CALL_H_
#define XENIA_KERNEL_BLOCKING_IO_CALL_H_

#include <memory>
#include <type_traits>

namespace xe {
namespace kernel {

// A call lent for as long as the caller waits for it: a function and the
// caller's own closure, where it stands. Nothing is copied or allocated, as
// wrapping the closure in a std::function did on every file request.
struct BlockingIoCall {
  void (*invoke)(void* context);
  void* context;

  void operator()() const { invoke(context); }

  // |fn| must outlive every use of the result.
  template <typename Fn>
  static BlockingIoCall Borrow(Fn& fn) {
    return {[](void* context) { (*static_cast<Fn*>(context))(); },
            const_cast<void*>(static_cast<const void*>(std::addressof(fn)))};
  }
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_BLOCKING_IO_CALL_H_
