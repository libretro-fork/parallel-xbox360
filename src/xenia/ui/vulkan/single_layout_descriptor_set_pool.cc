/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/vulkan/single_layout_descriptor_set_pool.h"

#include <algorithm>

#include "xenia/base/assert.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"

namespace xe {
namespace ui {
namespace vulkan {

SingleLayoutDescriptorSetPool::SingleLayoutDescriptorSetPool(
    const VulkanDevice* const vulkan_device, const uint32_t pool_set_count,
    const uint32_t set_layout_descriptor_counts_count,
    const VkDescriptorPoolSize* const set_layout_descriptor_counts,
    const VkDescriptorSetLayout set_layout)
    : vulkan_device_(vulkan_device),
      pool_set_count_(pool_set_count),
      pool_descriptor_count_count_(set_layout_descriptor_counts_count),
      set_layout_(set_layout) {
  assert_not_null(vulkan_device);
  assert_not_zero(pool_set_count);
  assert_true(set_layout_descriptor_counts_count <= kMaxDescriptorTypes);
  for (uint32_t i = 0; i < set_layout_descriptor_counts_count; ++i) {
    VkDescriptorPoolSize& pool_descriptor_type_count =
        pool_descriptor_counts_[i];
    const VkDescriptorPoolSize& set_layout_descriptor_type_count =
        set_layout_descriptor_counts[i];
    pool_descriptor_type_count.type = set_layout_descriptor_type_count.type;
    pool_descriptor_type_count.descriptorCount =
        set_layout_descriptor_type_count.descriptorCount * pool_set_count;
  }
}

SingleLayoutDescriptorSetPool::~SingleLayoutDescriptorSetPool() {
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();
  for (uint32_t i = 0; i < pools_.count; ++i) {
    dfn.vkDestroyDescriptorPool(
        device, VkDescriptorPool(xe_handle_pool_get(&pools_, i)), nullptr);
  }
  xe_handle_pool_free(&pools_);
  xe_handle_pool_free(&descriptor_sets_);
}

size_t SingleLayoutDescriptorSetPool::Allocate() {
  uint32_t index;
  if (!xe_handle_pool_take(&descriptor_sets_, &index)) {
    if (!CreatePool() || !xe_handle_pool_take(&descriptor_sets_, &index)) {
      return SIZE_MAX;
    }
  }
  return index;
}

bool SingleLayoutDescriptorSetPool::CreatePool() {
  if (!xe_handle_pool_reserve(&pools_, 1) ||
      !xe_handle_pool_reserve(&descriptor_sets_, pool_set_count_)) {
    return false;
  }
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();
  VkDescriptorPoolCreateInfo pool_create_info;
  pool_create_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_create_info.pNext = nullptr;
  pool_create_info.flags = 0;
  pool_create_info.maxSets = pool_set_count_;
  pool_create_info.poolSizeCount = pool_descriptor_count_count_;
  pool_create_info.pPoolSizes = pool_descriptor_counts_;
  VkDescriptorPool pool;
  if (dfn.vkCreateDescriptorPool(device, &pool_create_info, nullptr, &pool) !=
      VK_SUCCESS) {
    XELOGE("SingleLayoutDescriptorSetPool: Failed to create a descriptor pool");
    return false;
  }

  VkDescriptorSetLayout set_layouts[32];
  VkDescriptorSet sets[32];
  for (VkDescriptorSetLayout& set_layout : set_layouts) {
    set_layout = set_layout_;
  }
  VkDescriptorSetAllocateInfo descriptor_set_allocate_info;
  descriptor_set_allocate_info.sType =
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  descriptor_set_allocate_info.pNext = nullptr;
  descriptor_set_allocate_info.descriptorPool = pool;
  descriptor_set_allocate_info.pSetLayouts = set_layouts;
  uint32_t allocated = 0;
  while (allocated < pool_set_count_) {
    const uint32_t count =
        std::min(uint32_t(xe::countof(sets)), pool_set_count_ - allocated);
    descriptor_set_allocate_info.descriptorSetCount = count;
    if (dfn.vkAllocateDescriptorSets(device, &descriptor_set_allocate_info,
                                     sets) != VK_SUCCESS) {
      XELOGE(
          "SingleLayoutDescriptorSetPool: Failed to allocate descriptor sets");
      break;
    }
    for (uint32_t i = 0; i < count; ++i) {
      xe_handle_pool_put(&descriptor_sets_, uint64_t(sets[i]));
    }
    allocated += count;
  }
  if (!allocated) {
    dfn.vkDestroyDescriptorPool(device, pool, nullptr);
    return false;
  }
  xe_handle_pool_put(&pools_, uint64_t(pool));
  return true;
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe
