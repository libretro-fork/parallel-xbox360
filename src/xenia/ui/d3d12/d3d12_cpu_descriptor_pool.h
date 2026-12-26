/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_D3D12_D3D12_CPU_DESCRIPTOR_POOL_H_
#define XENIA_UI_D3D12_D3D12_CPU_DESCRIPTOR_POOL_H_

#include <cstdint>
#include <utility>

#include "libretro/core_handle_pool.h"
#include "xenia/base/assert.h"
#include "xenia/ui/d3d12/d3d12_provider.h"

namespace xe {
namespace ui {
namespace d3d12 {

// Single-descriptor pool with unique ownership of allocations. The pool must
// outlive the descriptors from it.
class D3D12CpuDescriptorPool {
 public:
  class Descriptor {
   public:
    Descriptor() = default;
    Descriptor(D3D12CpuDescriptorPool* pool, uint32_t index)
        : pool_(pool), index_(index) {}
    // Owns a descriptor in the pool exclusively.
    Descriptor(const Descriptor& descriptor) = delete;
    Descriptor& operator=(const Descriptor& descriptor) = delete;
    Descriptor(Descriptor&& descriptor)
        : pool_(std::exchange(descriptor.pool_, nullptr)),
          index_(descriptor.index_) {}
    Descriptor& operator=(Descriptor&& descriptor) {
      if (this != &descriptor) {
        Free();
        pool_ = std::exchange(descriptor.pool_, nullptr);
        index_ = descriptor.index_;
      }
      return *this;
    }
    ~Descriptor() { Free(); }
    void Free() {
      if (pool_) {
        xe_handle_pool_give_back(&pool_->descriptors_, index_);
        pool_ = nullptr;
      }
    }
    bool IsValid() const { return pool_ != nullptr; }
    operator bool() const { return IsValid(); }
    D3D12_CPU_DESCRIPTOR_HANDLE GetHandle() const {
      assert_true(IsValid());
      D3D12_CPU_DESCRIPTOR_HANDLE handle;
      handle.ptr = SIZE_T(xe_handle_pool_get(&pool_->descriptors_, index_));
      return handle;
    }

   private:
    D3D12CpuDescriptorPool* pool_ = nullptr;
    uint32_t index_ = 0;
  };

  D3D12CpuDescriptorPool(const ui::d3d12::D3D12Provider& provider,
                         D3D12_DESCRIPTOR_HEAP_TYPE type,
                         uint32_t heap_size_log2)
      : provider_(provider),
        type_(type),
        heap_size_(uint32_t(1) << heap_size_log2) {}
  D3D12CpuDescriptorPool(const D3D12CpuDescriptorPool& pool) = delete;
  D3D12CpuDescriptorPool& operator=(const D3D12CpuDescriptorPool& pool) =
      delete;
  ~D3D12CpuDescriptorPool();

  Descriptor AllocateDescriptor();

 private:
  const ui::d3d12::D3D12Provider& provider_;
  D3D12_DESCRIPTOR_HEAP_TYPE type_;
  uint32_t heap_size_;
  xe_handle_pool heaps_ = {};
  // The addresses of all in the heaps.
  xe_handle_pool descriptors_ = {};
};

}  // namespace d3d12
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_D3D12_D3D12_CPU_DESCRIPTOR_POOL_H_
