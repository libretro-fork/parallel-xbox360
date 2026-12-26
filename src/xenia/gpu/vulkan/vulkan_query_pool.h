/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_VULKAN_QUERY_POOL_H_
#define XENIA_GPU_VULKAN_VULKAN_QUERY_POOL_H_

#include <cstdint>

#include "xenia/gpu/command_processor.h"
#include "xenia/ui/vulkan/vulkan_api.h"

namespace xe {
namespace ui {
namespace vulkan {
class VulkanDevice;
}
}  // namespace ui

namespace gpu {
namespace vulkan {

class DeferredCommandBuffer;

// Vulkan occlusion query pool for ZPD reports and VIZ surveys. Queries live in
// VkQueryPool, results are copied to a persistent buffer via
// vkCmdCopyQueryPoolResults.
// vkCmdBeginQuery is only valid inside a render pass, queries get deferred
// when no pass is open and segments split at pass boundaries.
//
// Requires VK_EXT_host_query_reset (1.2 core) so slots can be reset on the
// CPU at release time, no paired vkCmdEndQuery needed.
//
// VK_QUERY_RESULT_WAIT_BIT in the copy removes the need for a separate
// availability check. Transfer barrier before InvalidateReadback covers non-
// coherent memory.
class VulkanQueryPool {
 public:
  // Which are in use, to be copied, and on their way.
  xe_query_slots slots = {};

  VulkanQueryPool() = default;
  VulkanQueryPool(const VulkanQueryPool&) = delete;
  VulkanQueryPool& operator=(const VulkanQueryPool&) = delete;
  ~VulkanQueryPool() { Shutdown(); }

  bool EnsureInitialized(const ui::vulkan::VulkanDevice* vulkan_device,
                         bool initialize_counter);
  void Shutdown();

  bool fbo_initialized() const {
    return query_pool_ != VK_NULL_HANDLE &&
           readback_buffer_ != VK_NULL_HANDLE && readback_mapping_ != nullptr;
  }

  bool counter_initialized() const {
    return counter_buffer_ != VK_NULL_HANDLE &&
           counter_memory_ != VK_NULL_HANDLE &&
           counter_readback_buffer_ != VK_NULL_HANDLE &&
           counter_readback_mapping_ != nullptr;
  }

  VkQueryPool query_pool() const { return query_pool_; }

  VkBuffer counter_buffer() const { return counter_buffer_; }

  // Makes it ready for its next use. False if this one is over already.
  bool ReleaseQueryIndex(uint32_t query_index, uint32_t query_generation);

  // ZPD needs precise sample counts, VIZ just needs a binary result.
  void BeginQuery(DeferredCommandBuffer& deferred_command_buffer,
                  uint32_t query_index, bool precise) const;
  void EndQuery(DeferredCommandBuffer& deferred_command_buffer,
                uint32_t query_index) const;
  // Clears one acquired slot. Must be recorded outside a render pass.
  void ClearCounter(DeferredCommandBuffer& deferred_command_buffer,
                    uint32_t query_index);
  // Clears every dirty free slot with as few fills as possible. Must be
  // recorded outside a render pass.
  void FlushCounterClears(DeferredCommandBuffer& deferred_command_buffer);
  void RecordResolveBatch(VkCommandBuffer command_buffer);

  void InvalidateReadback();

  xe_zpd_counts GetQueryReadbackValue(uint32_t query_index, bool counter,
                                      bool hybrid) const;

 private:
  const ui::vulkan::VulkanDevice* vulkan_device_ = nullptr;

  VkQueryPool query_pool_ = VK_NULL_HANDLE;

  VkBuffer readback_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory readback_memory_ = VK_NULL_HANDLE;
  uint64_t* readback_mapping_ = nullptr;
  // If not HOST_COHERENT, call InvalidateReadback before reading.
  bool readback_is_coherent_ = true;

  VkBuffer counter_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory counter_memory_ = VK_NULL_HANDLE;

  VkBuffer counter_readback_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory counter_readback_memory_ = VK_NULL_HANDLE;
  uint32_t* counter_readback_mapping_ = nullptr;
  bool counter_readback_is_coherent_ = true;

  bool tried_ = false;
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_VULKAN_QUERY_POOL_H_
