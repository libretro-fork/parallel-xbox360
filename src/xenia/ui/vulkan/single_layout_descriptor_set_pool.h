/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_VULKAN_SINGLE_DESCRIPTOR_SET_POOL_H_
#define XENIA_UI_VULKAN_SINGLE_DESCRIPTOR_SET_POOL_H_

#include <cstddef>
#include <cstdint>

#include "libretro/core_handle_pool.h"
#include "xenia/base/assert.h"
#include "xenia/ui/vulkan/vulkan_device.h"

namespace xe {
namespace ui {
namespace vulkan {

class SingleLayoutDescriptorSetPool {
 public:
  static constexpr uint32_t kMaxDescriptorTypes = 2;

  // set_layout_descriptor_counts must contain the numbers of descriptors of
  // each type in a single set with the layout (the multiplication by the pool
  // set count will be done internally). The descriptor set layout must not be
  // destroyed until this object is also destroyed. At most kMaxDescriptorTypes.
  SingleLayoutDescriptorSetPool(
      const VulkanDevice* vulkan_device, uint32_t pool_set_count,
      uint32_t set_layout_descriptor_counts_count,
      const VkDescriptorPoolSize* set_layout_descriptor_counts,
      VkDescriptorSetLayout set_layout);
  ~SingleLayoutDescriptorSetPool();

  // Returns SIZE_MAX in case of a failure.
  size_t Allocate();
  void Free(size_t index) {
    const bool was_allocated =
        xe_handle_pool_give_back(&descriptor_sets_, uint32_t(index));
    assert_true(was_allocated);
    (void)was_allocated;
  }
  VkDescriptorSet Get(size_t index) const {
    return VkDescriptorSet(
        xe_handle_pool_get(&descriptor_sets_, uint32_t(index)));
  }

 private:
  const VulkanDevice* vulkan_device_;
  uint32_t pool_set_count_;
  uint32_t pool_descriptor_count_count_;
  VkDescriptorPoolSize pool_descriptor_counts_[kMaxDescriptorTypes];
  VkDescriptorSetLayout set_layout_;

  // Makes a pool with all of its sets.
  bool CreatePool();

  xe_handle_pool pools_ = {};
  xe_handle_pool descriptor_sets_ = {};
};

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_VULKAN_SINGLE_DESCRIPTOR_SET_POOL_H_
