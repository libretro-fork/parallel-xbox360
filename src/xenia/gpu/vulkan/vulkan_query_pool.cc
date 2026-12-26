/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/gpu/vulkan/vulkan_query_pool.h"


#include "xenia/base/logging.h"
#include "xenia/gpu/vulkan/deferred_command_buffer.h"
#include "xenia/ui/vulkan/vulkan_device.h"
#include "xenia/ui/vulkan/vulkan_util.h"

namespace xe {
namespace gpu {
namespace vulkan {

bool VulkanQueryPool::EnsureInitialized(
    const ui::vulkan::VulkanDevice* vulkan_device, bool initialize_counter) {
  vulkan_device_ = vulkan_device;
  if (!vulkan_device_ || tried_) {
    return fbo_initialized();
  }
  // Once, with the context: a title that draws waits for no memory.
  tried_ = true;
  xe_query_slots_reset(&slots, false);

  const ui::vulkan::VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();

  auto initialize_host_query_path = [&]() -> bool {
    if (fbo_initialized()) {
      return true;
    }

    // Need VK_EXT_host_query_reset (1.2 core) to reset slots on the CPU
    // without a paired vkCmdEndQuery. May be unavailable on older drivers or
    // devices.
    if (!vulkan_device_->properties().hostQueryReset ||
        dfn.vkResetQueryPool == nullptr) {
      return false;
    }

    VkQueryPoolCreateInfo pool_info;
    pool_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    pool_info.pNext = nullptr;
    pool_info.flags = 0;
    pool_info.queryType = VK_QUERY_TYPE_OCCLUSION;
    pool_info.queryCount = XE_QUERY_SLOTS;
    pool_info.pipelineStatistics = 0;
    if (dfn.vkCreateQueryPool(device, &pool_info, nullptr, &query_pool_) !=
        VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to create the ZPD query "
          "pool, falling back to fake sample counts.");
      query_pool_ = VK_NULL_HANDLE;
      return false;
    }

    VkBufferCreateInfo readback_buffer_info;
    readback_buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    readback_buffer_info.pNext = nullptr;
    readback_buffer_info.flags = 0;
    readback_buffer_info.size = sizeof(uint64_t) * XE_QUERY_SLOTS;
    readback_buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    readback_buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    readback_buffer_info.queueFamilyIndexCount = 0;
    readback_buffer_info.pQueueFamilyIndices = nullptr;
    if (dfn.vkCreateBuffer(device, &readback_buffer_info, nullptr,
                           &readback_buffer_) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to create the ZPD query "
          "readback buffer, falling back to fake sample counts.");
      dfn.vkDestroyQueryPool(device, query_pool_, nullptr);
      query_pool_ = VK_NULL_HANDLE;
      return false;
    }

    VkMemoryRequirements readback_mem_reqs;
    dfn.vkGetBufferMemoryRequirements(device, readback_buffer_,
                                      &readback_mem_reqs);

    VkMemoryAllocateInfo readback_alloc_info;
    readback_alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    readback_alloc_info.pNext = nullptr;
    readback_alloc_info.allocationSize = readback_mem_reqs.size;
    readback_alloc_info.memoryTypeIndex = ui::vulkan::util::ChooseMemoryType(
        vulkan_device_->memory_types(), readback_mem_reqs.memoryTypeBits,
        ui::vulkan::util::MemoryPurpose::kReadback);
    if (readback_alloc_info.memoryTypeIndex == UINT32_MAX ||
        dfn.vkAllocateMemory(device, &readback_alloc_info, nullptr,
                             &readback_memory_) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to allocate ZPD query "
          "readback memory, falling back to fake sample counts.");
      dfn.vkDestroyBuffer(device, readback_buffer_, nullptr);
      readback_buffer_ = VK_NULL_HANDLE;
      dfn.vkDestroyQueryPool(device, query_pool_, nullptr);
      query_pool_ = VK_NULL_HANDLE;
      return false;
    }

    readback_is_coherent_ = (vulkan_device_->memory_types().host_coherent &
                             (1u << readback_alloc_info.memoryTypeIndex)) != 0;

    if (dfn.vkBindBufferMemory(device, readback_buffer_, readback_memory_, 0) !=
        VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to bind ZPD query readback "
          "buffer memory, falling back to fake sample counts.");
      dfn.vkFreeMemory(device, readback_memory_, nullptr);
      readback_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, readback_buffer_, nullptr);
      readback_buffer_ = VK_NULL_HANDLE;
      dfn.vkDestroyQueryPool(device, query_pool_, nullptr);
      query_pool_ = VK_NULL_HANDLE;
      return false;
    }

    void* mapping = nullptr;
    if (dfn.vkMapMemory(device, readback_memory_, 0, VK_WHOLE_SIZE, 0,
                        &mapping) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to map ZPD query readback "
          "memory, falling back to fake sample counts.");
      dfn.vkFreeMemory(device, readback_memory_, nullptr);
      readback_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, readback_buffer_, nullptr);
      readback_buffer_ = VK_NULL_HANDLE;
      dfn.vkDestroyQueryPool(device, query_pool_, nullptr);
      query_pool_ = VK_NULL_HANDLE;
      return false;
    }

    readback_mapping_ = reinterpret_cast<uint64_t*>(mapping);

    dfn.vkResetQueryPool(device, query_pool_, 0, XE_QUERY_SLOTS);
    return true;
  };

  auto initialize_counter_path = [&]() -> bool {
    if (counter_initialized()) {
      return true;
    }

    VkBufferCreateInfo counter_buffer_info;
    counter_buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    counter_buffer_info.pNext = nullptr;
    counter_buffer_info.flags = 0;
    counter_buffer_info.size = XE_ZPD_SLOT_BYTES * XE_QUERY_SLOTS;
    counter_buffer_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    counter_buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    counter_buffer_info.queueFamilyIndexCount = 0;
    counter_buffer_info.pQueueFamilyIndices = nullptr;
    if (dfn.vkCreateBuffer(device, &counter_buffer_info, nullptr,
                           &counter_buffer_) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to create the ZPD counter "
          "buffer, falling back to fake sample counts.");
      counter_buffer_ = VK_NULL_HANDLE;
      return false;
    }

    VkMemoryRequirements counter_mem_reqs;
    dfn.vkGetBufferMemoryRequirements(device, counter_buffer_,
                                      &counter_mem_reqs);

    VkMemoryAllocateInfo counter_alloc_info;
    counter_alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    counter_alloc_info.pNext = nullptr;
    counter_alloc_info.allocationSize = counter_mem_reqs.size;
    counter_alloc_info.memoryTypeIndex = ui::vulkan::util::ChooseMemoryType(
        vulkan_device_->memory_types(), counter_mem_reqs.memoryTypeBits,
        ui::vulkan::util::MemoryPurpose::kDeviceLocal);
    if (counter_alloc_info.memoryTypeIndex == UINT32_MAX ||
        dfn.vkAllocateMemory(device, &counter_alloc_info, nullptr,
                             &counter_memory_) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to allocate ZPD counter "
          "memory, falling back to fake sample counts.");
      dfn.vkDestroyBuffer(device, counter_buffer_, nullptr);
      counter_buffer_ = VK_NULL_HANDLE;
      return false;
    }

    if (dfn.vkBindBufferMemory(device, counter_buffer_, counter_memory_, 0) !=
        VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to bind ZPD counter "
          "buffer memory, falling back to fake sample counts.");
      dfn.vkFreeMemory(device, counter_memory_, nullptr);
      counter_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, counter_buffer_, nullptr);
      counter_buffer_ = VK_NULL_HANDLE;
      return false;
    }

    VkBufferCreateInfo readback_buffer_info;
    readback_buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    readback_buffer_info.pNext = nullptr;
    readback_buffer_info.flags = 0;
    readback_buffer_info.size = XE_ZPD_SLOT_BYTES * XE_QUERY_SLOTS;
    readback_buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    readback_buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    readback_buffer_info.queueFamilyIndexCount = 0;
    readback_buffer_info.pQueueFamilyIndices = nullptr;
    if (dfn.vkCreateBuffer(device, &readback_buffer_info, nullptr,
                           &counter_readback_buffer_) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to create the ZPD counter "
          "readback buffer, falling back to fake sample counts.");
      dfn.vkFreeMemory(device, counter_memory_, nullptr);
      counter_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, counter_buffer_, nullptr);
      counter_buffer_ = VK_NULL_HANDLE;
      return false;
    }

    VkMemoryRequirements readback_mem_reqs;
    dfn.vkGetBufferMemoryRequirements(device, counter_readback_buffer_,
                                      &readback_mem_reqs);

    VkMemoryAllocateInfo readback_alloc_info;
    readback_alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    readback_alloc_info.pNext = nullptr;
    readback_alloc_info.allocationSize = readback_mem_reqs.size;
    readback_alloc_info.memoryTypeIndex = ui::vulkan::util::ChooseMemoryType(
        vulkan_device_->memory_types(), readback_mem_reqs.memoryTypeBits,
        ui::vulkan::util::MemoryPurpose::kReadback);
    if (readback_alloc_info.memoryTypeIndex == UINT32_MAX ||
        dfn.vkAllocateMemory(device, &readback_alloc_info, nullptr,
                             &counter_readback_memory_) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to allocate ZPD counter "
          "readback memory, falling back to fake sample counts.");
      dfn.vkDestroyBuffer(device, counter_readback_buffer_, nullptr);
      counter_readback_buffer_ = VK_NULL_HANDLE;
      dfn.vkFreeMemory(device, counter_memory_, nullptr);
      counter_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, counter_buffer_, nullptr);
      counter_buffer_ = VK_NULL_HANDLE;
      return false;
    }

    counter_readback_is_coherent_ =
        (vulkan_device_->memory_types().host_coherent &
         (1u << readback_alloc_info.memoryTypeIndex)) != 0;

    if (dfn.vkBindBufferMemory(device, counter_readback_buffer_,
                               counter_readback_memory_, 0) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to bind ZPD counter "
          "readback buffer memory, falling back to fake sample counts.");
      dfn.vkFreeMemory(device, counter_readback_memory_, nullptr);
      counter_readback_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, counter_readback_buffer_, nullptr);
      counter_readback_buffer_ = VK_NULL_HANDLE;
      dfn.vkFreeMemory(device, counter_memory_, nullptr);
      counter_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, counter_buffer_, nullptr);
      counter_buffer_ = VK_NULL_HANDLE;
      return false;
    }

    void* counter_readback_mapping = nullptr;
    if (dfn.vkMapMemory(device, counter_readback_memory_, 0, VK_WHOLE_SIZE, 0,
                        &counter_readback_mapping) != VK_SUCCESS) {
      XELOGW(
          "VulkanQueryPool: Failed to map ZPD counter "
          "readback memory, falling back to fake sample counts.");
      dfn.vkFreeMemory(device, counter_readback_memory_, nullptr);
      counter_readback_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, counter_readback_buffer_, nullptr);
      counter_readback_buffer_ = VK_NULL_HANDLE;
      dfn.vkFreeMemory(device, counter_memory_, nullptr);
      counter_memory_ = VK_NULL_HANDLE;
      dfn.vkDestroyBuffer(device, counter_buffer_, nullptr);
      counter_buffer_ = VK_NULL_HANDLE;
      return false;
    }

    counter_readback_mapping_ =
        reinterpret_cast<uint32_t*>(counter_readback_mapping);

    // Every slot starts out dirty and gets cleared before using.
    xe_query_slots_reset(&slots, true);
    return true;
  };

  bool any_initialized = false;
  if (initialize_host_query_path()) {
    any_initialized = true;
  }
  if (initialize_counter && initialize_counter_path()) {
    any_initialized = true;
  }
  return any_initialized;
}

void VulkanQueryPool::Shutdown() {
  slots.count = 0;
  xe_query_clear(&slots.copy_host);
  xe_query_clear(&slots.copy_counter);
  if (!vulkan_device_) {
    query_pool_ = VK_NULL_HANDLE;
    readback_buffer_ = VK_NULL_HANDLE;
    readback_memory_ = VK_NULL_HANDLE;
    readback_mapping_ = nullptr;
    readback_is_coherent_ = true;
    counter_buffer_ = VK_NULL_HANDLE;
    counter_memory_ = VK_NULL_HANDLE;
    counter_readback_buffer_ = VK_NULL_HANDLE;
    counter_readback_memory_ = VK_NULL_HANDLE;
    counter_readback_mapping_ = nullptr;
    counter_readback_is_coherent_ = true;
    tried_ = false;
    return;
  }

  const ui::vulkan::VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();

  tried_ = false;
  readback_is_coherent_ = true;
  counter_readback_is_coherent_ = true;

  if (counter_readback_mapping_ && counter_readback_memory_ != VK_NULL_HANDLE) {
    dfn.vkUnmapMemory(device, counter_readback_memory_);
  }
  counter_readback_mapping_ = nullptr;

  if (counter_readback_buffer_ != VK_NULL_HANDLE) {
    dfn.vkDestroyBuffer(device, counter_readback_buffer_, nullptr);
  }
  counter_readback_buffer_ = VK_NULL_HANDLE;

  if (counter_readback_memory_ != VK_NULL_HANDLE) {
    dfn.vkFreeMemory(device, counter_readback_memory_, nullptr);
  }
  counter_readback_memory_ = VK_NULL_HANDLE;

  if (counter_buffer_ != VK_NULL_HANDLE) {
    dfn.vkDestroyBuffer(device, counter_buffer_, nullptr);
  }
  counter_buffer_ = VK_NULL_HANDLE;

  if (counter_memory_ != VK_NULL_HANDLE) {
    dfn.vkFreeMemory(device, counter_memory_, nullptr);
  }
  counter_memory_ = VK_NULL_HANDLE;

  if (readback_mapping_ && readback_memory_ != VK_NULL_HANDLE) {
    dfn.vkUnmapMemory(device, readback_memory_);
  }
  readback_mapping_ = nullptr;

  if (readback_buffer_ != VK_NULL_HANDLE) {
    dfn.vkDestroyBuffer(device, readback_buffer_, nullptr);
  }
  readback_buffer_ = VK_NULL_HANDLE;

  if (readback_memory_ != VK_NULL_HANDLE) {
    dfn.vkFreeMemory(device, readback_memory_, nullptr);
  }
  readback_memory_ = VK_NULL_HANDLE;

  if (query_pool_ != VK_NULL_HANDLE) {
    dfn.vkDestroyQueryPool(device, query_pool_, nullptr);
  }
  query_pool_ = VK_NULL_HANDLE;
}

bool VulkanQueryPool::ReleaseQueryIndex(uint32_t query_index,
                                        uint32_t query_generation) {
  if (!xe_query_release(&slots, query_index, query_generation,
                        counter_initialized())) {
    return false;
  }
  if (query_pool_ != VK_NULL_HANDLE) {
    // Immediately reset the slot on the CPU so it's ready for its next use
    // without requiring a paired EndQuery.
    vulkan_device_->functions().vkResetQueryPool(vulkan_device_->device(),
                                                 query_pool_, query_index, 1);
  }
  return true;
}

void VulkanQueryPool::BeginQuery(DeferredCommandBuffer& deferred_command_buffer,
                                 uint32_t query_index, bool precise) const {
  assert_true(query_pool_ != VK_NULL_HANDLE && query_index < XE_QUERY_SLOTS);
  // Precise bit is crucial for ZPD. Most titles tested actually care about
  // the sample counts, not just 0 vs non-zero.
  deferred_command_buffer.CmdVkBeginQuery(
      query_pool_, query_index, precise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
}

void VulkanQueryPool::EndQuery(DeferredCommandBuffer& deferred_command_buffer,
                               uint32_t query_index) const {
  assert_true(query_pool_ != VK_NULL_HANDLE && query_index < XE_QUERY_SLOTS);
  deferred_command_buffer.CmdVkEndQuery(query_pool_, query_index);
}

void VulkanQueryPool::ClearCounter(
    DeferredCommandBuffer& deferred_command_buffer, uint32_t query_index) {
  assert_true(counter_initialized() && query_index < XE_QUERY_SLOTS);
  xe_query_take(&slots.stale, query_index);

  VkDeviceSize offset =
      static_cast<VkDeviceSize>(query_index) * XE_ZPD_SLOT_BYTES;

  VkBufferMemoryBarrier drain_barrier;
  drain_barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  drain_barrier.pNext = nullptr;
  drain_barrier.srcAccessMask =
      VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  drain_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  drain_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  drain_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  drain_barrier.buffer = counter_buffer_;
  drain_barrier.offset = offset;
  drain_barrier.size = XE_ZPD_SLOT_BYTES;
  deferred_command_buffer.CmdVkPipelineBarrier(
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &drain_barrier, 0,
      nullptr);

  deferred_command_buffer.CmdVkFillBuffer(counter_buffer_, offset,
                                          XE_ZPD_SLOT_BYTES, 0);

  VkBufferMemoryBarrier ready_barrier;
  ready_barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  ready_barrier.pNext = nullptr;
  ready_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  ready_barrier.dstAccessMask =
      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  ready_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  ready_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  ready_barrier.buffer = counter_buffer_;
  ready_barrier.offset = offset;
  ready_barrier.size = XE_ZPD_SLOT_BYTES;

  deferred_command_buffer.CmdVkPipelineBarrier(
      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
      0, nullptr, 1, &ready_barrier, 0, nullptr);
}

void VulkanQueryPool::FlushCounterClears(
    DeferredCommandBuffer& deferred_command_buffer) {
  if (!slots.unused_stale) {
    return;
  }
  assert_true(counter_initialized());

  // One barrier pair around all of the fills, since a released slot can have
  // been written by shader atomics or by a previous fill.
  VkBufferMemoryBarrier drain_barrier;
  drain_barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  drain_barrier.pNext = nullptr;
  drain_barrier.srcAccessMask =
      VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  drain_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  drain_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  drain_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  drain_barrier.buffer = counter_buffer_;
  drain_barrier.offset = 0;
  drain_barrier.size = VK_WHOLE_SIZE;
  deferred_command_buffer.CmdVkPipelineBarrier(
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &drain_barrier, 0,
      nullptr);

  // Contiguous fills, then they're clean.
  xe_query_run run = {0, 0};
  while (xe_query_next_stale(&slots, run.start + run.count, &run)) {
    deferred_command_buffer.CmdVkFillBuffer(
        counter_buffer_, VkDeviceSize(run.start) * XE_ZPD_SLOT_BYTES,
        VkDeviceSize(run.count) * XE_ZPD_SLOT_BYTES, 0);
  }
  xe_query_cleaned(&slots);

  VkBufferMemoryBarrier ready_barrier;
  ready_barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  ready_barrier.pNext = nullptr;
  ready_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  ready_barrier.dstAccessMask =
      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  ready_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  ready_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  ready_barrier.buffer = counter_buffer_;
  ready_barrier.offset = 0;
  ready_barrier.size = VK_WHOLE_SIZE;
  deferred_command_buffer.CmdVkPipelineBarrier(
      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
      0, nullptr, 1, &ready_barrier, 0, nullptr);
}

void VulkanQueryPool::RecordResolveBatch(VkCommandBuffer command_buffer) {
  if (!slots.copy_host.count && !slots.copy_counter.count) {
    return;
  }
  const ui::vulkan::VulkanDevice::Functions& dfn = vulkan_device_->functions();
  xe_query_run run;

  VkBufferMemoryBarrier barriers[2];
  uint32_t barrier_count = 0;
  barriers[0].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  barriers[0].pNext = nullptr;
  barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[0].offset = 0;
  barriers[0].size = VK_WHOLE_SIZE;

  if (slots.copy_counter.count) {
    assert_true(counter_initialized());
    // Include TRANSFER_WRITE so that slots cleared by vkCmdFillBuffer with no
    // subsequent fragment writes are also covered. A fully occluded query sees
    // the fill as its last write, not a shader atomic.
    barriers[0].srcAccessMask =
        VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].buffer = counter_buffer_;
    dfn.vkCmdPipelineBarrier(
        command_buffer,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, barriers, 0, nullptr);
  }

  // Now what the host reads.
  barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barriers[0].dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  barriers[1] = barriers[0];

  if (slots.copy_host.count) {
    assert_true(fbo_initialized());
    for (run.start = run.count = 0; xe_query_next(
             &slots.copy_host, nullptr, run.start + run.count, &run);) {
      // WAIT_BIT blocks until available. No separate availability check
      // needed.
      dfn.vkCmdCopyQueryPoolResults(
          command_buffer, query_pool_, run.start, run.count, readback_buffer_,
          VkDeviceSize(run.start) * sizeof(uint64_t), sizeof(uint64_t),
          VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    }
    xe_query_clear(&slots.copy_host);
    barriers[barrier_count++].buffer = readback_buffer_;
  }

  if (slots.copy_counter.count) {
    VkBufferCopy regions[32];
    uint32_t region_count = 0;
    for (run.start = run.count = 0; xe_query_next(
             &slots.copy_counter, nullptr, run.start + run.count, &run);) {
      if (region_count == xe::countof(regions)) {
        dfn.vkCmdCopyBuffer(command_buffer, counter_buffer_,
                            counter_readback_buffer_, region_count, regions);
        region_count = 0;
      }
      VkBufferCopy& region = regions[region_count++];
      region.srcOffset = VkDeviceSize(run.start) * XE_ZPD_SLOT_BYTES;
      region.dstOffset = region.srcOffset;
      region.size = VkDeviceSize(run.count) * XE_ZPD_SLOT_BYTES;
    }
    dfn.vkCmdCopyBuffer(command_buffer, counter_buffer_,
                        counter_readback_buffer_, region_count, regions);
    xe_query_clear(&slots.copy_counter);
    barriers[barrier_count++].buffer = counter_readback_buffer_;
  }

  dfn.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                           barrier_count, barriers, 0, nullptr);
}

void VulkanQueryPool::InvalidateReadback() {
  if (vulkan_device_) {
    const ui::vulkan::VulkanDevice::Functions& dfn =
        vulkan_device_->functions();
    const VkDevice device = vulkan_device_->device();

    if (!readback_is_coherent_ && readback_memory_ != VK_NULL_HANDLE &&
        readback_mapping_) {
      // Invalidates the CPU-side cache so the persistent mapping reflects the
      // GPU writes made by vkCmdCopyQueryPoolResults. Not needed on
      // HOST_COHERENT.
      VkMappedMemoryRange range;
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.pNext = nullptr;
      range.memory = readback_memory_;
      range.offset = 0;
      range.size = VK_WHOLE_SIZE;
      dfn.vkInvalidateMappedMemoryRanges(device, 1, &range);
    }

    if (!counter_readback_is_coherent_ &&
        counter_readback_memory_ != VK_NULL_HANDLE &&
        counter_readback_mapping_) {
      VkMappedMemoryRange range;
      range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
      range.pNext = nullptr;
      range.memory = counter_readback_memory_;
      range.offset = 0;
      range.size = VK_WHOLE_SIZE;
      dfn.vkInvalidateMappedMemoryRanges(device, 1, &range);
    }
  }
}

xe_zpd_counts VulkanQueryPool::GetQueryReadbackValue(uint32_t query_index,
                                                     bool counter,
                                                     bool hybrid) const {
  assert_true(query_index < XE_QUERY_SLOTS && readback_mapping_);
  const uint32_t* counter_slot =
      counter_readback_mapping_
          ? counter_readback_mapping_ + query_index * XE_ZPD_SLOT_WORDS
          : nullptr;
  if (counter) {
    assert_not_null(counter_slot);
    return xe_zpd_slot(counter_slot);
  }
  uint64_t passed = readback_mapping_[query_index];
  if (hybrid) {
    assert_not_null(counter_slot);
    return xe_zpd_passed_of(passed, counter_slot[XE_ZPD_SLOT_TOTAL]);
  }
  return xe_zpd_passed(passed);
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe
