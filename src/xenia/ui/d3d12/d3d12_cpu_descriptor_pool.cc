/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/d3d12/d3d12_cpu_descriptor_pool.h"

#include "xenia/base/logging.h"

namespace xe {
namespace ui {
namespace d3d12 {

D3D12CpuDescriptorPool::~D3D12CpuDescriptorPool() {
  for (uint32_t i = 0; i < heaps_.count; ++i) {
    reinterpret_cast<ID3D12DescriptorHeap*>(
        uintptr_t(xe_handle_pool_get(&heaps_, i)))
        ->Release();
  }
  xe_handle_pool_free(&heaps_);
  xe_handle_pool_free(&descriptors_);
}

D3D12CpuDescriptorPool::Descriptor
D3D12CpuDescriptorPool::AllocateDescriptor() {
  uint32_t index;
  if (xe_handle_pool_take(&descriptors_, &index)) {
    return Descriptor(this, index);
  }
  // Another heap, once it is certain that it and all in it can be kept.
  if (!xe_handle_pool_reserve(&heaps_, 1) ||
      !xe_handle_pool_reserve(&descriptors_, heap_size_)) {
    return Descriptor();
  }
  D3D12_DESCRIPTOR_HEAP_DESC descriptor_heap_desc;
  descriptor_heap_desc.Type = type_;
  descriptor_heap_desc.NumDescriptors = heap_size_;
  descriptor_heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
  descriptor_heap_desc.NodeMask = 0;
  ID3D12DescriptorHeap* descriptor_heap;
  if (FAILED(provider_.GetDevice()->CreateDescriptorHeap(
          &descriptor_heap_desc, IID_PPV_ARGS(&descriptor_heap)))) {
    XELOGE(
        "Failed to create a non-shader-visible descriptor heap for {} "
        "descriptors",
        heap_size_);
    return Descriptor();
  }
  xe_handle_pool_put(&heaps_, uintptr_t(descriptor_heap));
  const D3D12_CPU_DESCRIPTOR_HANDLE heap_start =
      xe_d3d12_heap_cpu(descriptor_heap);
  for (uint32_t i = heap_size_; i--;) {
    xe_handle_pool_put(&descriptors_,
                       provider_.OffsetDescriptor(type_, heap_start, i).ptr);
  }
  xe_handle_pool_take(&descriptors_, &index);
  return Descriptor(this, index);
}

}  // namespace d3d12
}  // namespace ui
}  // namespace xe
