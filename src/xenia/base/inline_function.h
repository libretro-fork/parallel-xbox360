/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_INLINE_FUNCTION_H_
#define XENIA_BASE_INLINE_FUNCTION_H_

#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace xe {

// A callable kept inside the object that holds it: what std::function does,
// without ever going to the heap. A closure that does not fit in |Capacity|
// bytes does not compile, so the size is a decision and not a surprise.
// Movable, not copyable.
template <typename Signature, std::size_t Capacity>
class InlineFunction;

template <typename Result, typename... Args, std::size_t Capacity>
class InlineFunction<Result(Args...), Capacity> {
 public:
  InlineFunction() = default;

  template <typename Fn, typename Stored = std::decay_t<Fn>,
            typename = std::enable_if_t<
                !std::is_same_v<Stored, InlineFunction>>>
  InlineFunction(Fn&& fn) {
    static_assert(sizeof(Stored) <= Capacity,
                  "the closure is larger than its inline storage");
    static_assert(alignof(Stored) <= alignof(std::max_align_t),
                  "the closure is over-aligned");
    static_assert(std::is_nothrow_move_constructible_v<Stored>,
                  "the closure must move without throwing");
    new (storage_) Stored(std::forward<Fn>(fn));
    ops_ = &kOps<Stored>;
  }

  InlineFunction(InlineFunction&& other) noexcept { TakeFrom(other); }
  InlineFunction& operator=(InlineFunction&& other) noexcept {
    if (this != &other) {
      Reset();
      TakeFrom(other);
    }
    return *this;
  }
  InlineFunction(const InlineFunction&) = delete;
  InlineFunction& operator=(const InlineFunction&) = delete;

  ~InlineFunction() { Reset(); }

  explicit operator bool() const { return ops_ != nullptr; }

  Result operator()(Args... args) {
    return ops_->invoke(storage_, std::forward<Args>(args)...);
  }

 private:
  struct Ops {
    Result (*invoke)(void* stored, Args&&... args);
    // Moves into |to|, which holds nothing, and ends |from|.
    void (*relocate)(void* to, void* from);
    void (*destroy)(void* stored);
  };

  template <typename Stored>
  static constexpr Ops kOps = {
      [](void* stored, Args&&... args) -> Result {
        return (*static_cast<Stored*>(stored))(std::forward<Args>(args)...);
      },
      [](void* to, void* from) {
        new (to) Stored(std::move(*static_cast<Stored*>(from)));
        static_cast<Stored*>(from)->~Stored();
      },
      [](void* stored) { static_cast<Stored*>(stored)->~Stored(); }};

  void Reset() {
    if (ops_) {
      ops_->destroy(storage_);
      ops_ = nullptr;
    }
  }

  void TakeFrom(InlineFunction& other) {
    if (other.ops_) {
      other.ops_->relocate(storage_, other.storage_);
      ops_ = other.ops_;
      other.ops_ = nullptr;
    }
  }

  alignas(std::max_align_t) unsigned char storage_[Capacity];
  const Ops* ops_ = nullptr;
};

// The same for closures that are plain data, which is what a few captured
// integers and a pointer are: copied as bytes, so the holder can be copied
// too. Anything with a constructor or destructor of its own does not compile.
template <typename Signature, std::size_t Capacity>
class InlinePlainFunction;

template <typename Result, typename... Args, std::size_t Capacity>
class InlinePlainFunction<Result(Args...), Capacity> {
 public:
  InlinePlainFunction() = default;

  template <typename Fn, typename Stored = std::decay_t<Fn>,
            typename = std::enable_if_t<
                !std::is_same_v<Stored, InlinePlainFunction>>>
  InlinePlainFunction(Fn&& fn) {
    static_assert(sizeof(Stored) <= Capacity,
                  "the closure is larger than its inline storage");
    static_assert(alignof(Stored) <= alignof(std::max_align_t),
                  "the closure is over-aligned");
    static_assert(std::is_trivially_copyable_v<Stored> &&
                      std::is_trivially_destructible_v<Stored>,
                  "the closure must be plain data");
    new (storage_) Stored(std::forward<Fn>(fn));
    invoke_ = [](const unsigned char* storage, Args... args) -> Result {
      return (*std::launder(reinterpret_cast<const Stored*>(storage)))(
          std::forward<Args>(args)...);
    };
  }

  explicit operator bool() const { return invoke_ != nullptr; }

  Result operator()(Args... args) const {
    return invoke_(storage_, std::forward<Args>(args)...);
  }

 private:
  Result (*invoke_)(const unsigned char* storage, Args... args) = nullptr;
  alignas(std::max_align_t) unsigned char storage_[Capacity] = {};
};

}  // namespace xe

#endif  // XENIA_BASE_INLINE_FUNCTION_H_
