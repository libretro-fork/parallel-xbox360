/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/vulkan/vulkan_presenter.h"

#include <cstdint>

#include "xenia/base/assert.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/platform.h"
#include "xenia/ui/vulkan/vulkan_util.h"

namespace xe {
namespace ui {
namespace vulkan {

VulkanPresenter::~VulkanPresenter() {
  guest_output_image_refresher_completion_timeline_.AwaitAllSubmissions();
  DestroyGPUBlitResources();
}
#ifdef XENIA_LIBRETRO
void VulkanPresenter::DestroyGPUReadbackResources() {
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();
  for (GPUBlitResources::ReadbackSlot& slot : gpu_blit_.readback_slots) {
    if (slot.readback_mapped && slot.readback_memory) {
      dfn.vkUnmapMemory(device, slot.readback_memory);
    }
    if (slot.readback_buffer) dfn.vkDestroyBuffer(device, slot.readback_buffer, nullptr);
    if (slot.readback_memory) dfn.vkFreeMemory(device, slot.readback_memory, nullptr);
    if (slot.blit_image) dfn.vkDestroyImage(device, slot.blit_image, nullptr);
    if (slot.blit_memory) dfn.vkFreeMemory(device, slot.blit_memory, nullptr);
    if (slot.cmd_pool) dfn.vkDestroyCommandPool(device, slot.cmd_pool, nullptr);
    slot = {};
  }
  xe_readback_ring_reset(&gpu_blit_.ring);
  gpu_blit_.width = 0;
  gpu_blit_.height = 0;
}

void VulkanPresenter::DestroyGPUBlitResources() {
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();

  // The copies still in flight use what goes here. Nothing else waits for
  // them: this is for when the presenter goes.
  guest_output_blit_completion_timeline_.AwaitAllSubmissions();
  DestroyGPUReadbackResources();
  for (GPUBlitResources::DirectSlot& slot : gpu_blit_.direct_slots) {
    if (slot.cmd_pool) dfn.vkDestroyCommandPool(device, slot.cmd_pool, nullptr);
  }
  gpu_blit_ = {};
}

bool VulkanPresenter::CreateGPUReadbackResources(uint32_t w, uint32_t h) {
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();
  uint32_t qf = vulkan_device_->queue_family_graphics_compute();

  for (GPUBlitResources::ReadbackSlot& slot : gpu_blit_.readback_slots) {
    // Command pool
    VkCommandPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = qf;
    if (dfn.vkCreateCommandPool(device, &pool_info, nullptr, &slot.cmd_pool) != VK_SUCCESS) {
      XELOGE("VulkanPresenter: Failed to create GPU blit command pool");
      return false;
    }

    VkCommandBufferAllocateInfo alloc_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc_info.commandPool = slot.cmd_pool;
    alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc_info.commandBufferCount = 1;
    if (dfn.vkAllocateCommandBuffers(device, &alloc_info, &slot.cmd) != VK_SUCCESS) {
      XELOGE("VulkanPresenter: Failed to allocate GPU blit command buffer");
      return false;
    }

    // Intermediate R8G8B8A8 blit image (device-local)
    VkImageCreateInfo img_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    img_info.imageType = VK_IMAGE_TYPE_2D;
    img_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_info.extent = {w, h, 1};
    img_info.mipLevels = 1;
    img_info.arrayLayers = 1;
    img_info.samples = VK_SAMPLE_COUNT_1_BIT;
    img_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    img_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    img_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!util::CreateDedicatedAllocationImage(
            vulkan_device_, img_info, util::MemoryPurpose::kDeviceLocal,
            slot.blit_image, slot.blit_memory)) {
      XELOGE("VulkanPresenter: Failed to create GPU blit image");
      return false;
    }

    // Readback buffer
    VkDeviceSize buf_size = VkDeviceSize(w) * h * 4;
    if (!util::CreateDedicatedAllocationBuffer(
            vulkan_device_, buf_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            util::MemoryPurpose::kReadback, slot.readback_buffer,
            slot.readback_memory)) {
      XELOGE("VulkanPresenter: Failed to create GPU blit readback buffer");
      return false;
    }
    if (dfn.vkMapMemory(device, slot.readback_memory, 0, VK_WHOLE_SIZE, 0,
                         &slot.readback_mapped) != VK_SUCCESS) {
      XELOGE("VulkanPresenter: Failed to map GPU blit readback buffer");
      return false;
    }
  }

  gpu_blit_.width = w;
  gpu_blit_.height = h;
  return true;
}

bool VulkanPresenter::CaptureGuestOutputGPUBlit(const void*& data_out,
                                                 uint32_t& width_out,
                                                 uint32_t& height_out) {
  // Acquire the guest output image
  std::shared_ptr<GuestOutputImage> guest_output_image;
  {
    uint32_t guest_output_mailbox_index;
    auto guest_output_consumer_lease(
        ConsumeGuestOutput(guest_output_mailbox_index));
    if (guest_output_mailbox_index != UINT32_MAX) {
      assert_true(guest_output_images_[guest_output_mailbox_index]
                      .ever_successfully_refreshed);
      guest_output_image =
          guest_output_images_[guest_output_mailbox_index].image;
    }
  }
  if (!guest_output_image) {
    return false;
  }

  VkExtent2D extent = guest_output_image->extent();
  uint32_t w = extent.width;
  uint32_t h = extent.height;
  if (w == 0 || h == 0) return false;
  width_out = w;
  height_out = h;

  // Nothing here waits for the GPU (core_readback_ring.h): the picture goes
  // to a readback buffer, and what is returned is the newest one that got
  // there.
  const uint64_t completed =
      guest_output_blit_completion_timeline_.UpdateAndGetCompletedSubmission();

  // Ensure persistent resources match the current dimensions, once no copy
  // into the ones there are is in flight.
  if (gpu_blit_.width != w || gpu_blit_.height != h) {
    if (!xe_readback_ring_idle(&gpu_blit_.ring, completed)) {
      return false;
    }
    DestroyGPUReadbackResources();
    if (!CreateGPUReadbackResources(w, h)) {
      DestroyGPUReadbackResources();
      return false;
    }
  }

  // The newest finished picture. Its slot is not copied into by this call,
  // so the caller reads it until the next.
  const int newest = xe_readback_ring_newest(&gpu_blit_.ring, completed);
  if (newest >= 0) {
    xe_readback_ring_show(&gpu_blit_.ring, newest);
    data_out = gpu_blit_.readback_slots[newest].readback_mapped;
  }

  // This call's picture, for a later one to return.
  const int writable =
      xe_readback_ring_writable(&gpu_blit_.ring, completed, newest);
  if (writable < 0) {
    return newest >= 0;
  }
  GPUBlitResources::ReadbackSlot& slot = gpu_blit_.readback_slots[writable];
  slot.source.reset();

  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();

  // Reset command pool (implicitly resets the command buffer)
  dfn.vkResetCommandPool(device, slot.cmd_pool, 0);

  VkCommandBufferBeginInfo begin_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (dfn.vkBeginCommandBuffer(slot.cmd, &begin_info) != VK_SUCCESS) {
    return newest >= 0;
  }

  VkImageMemoryBarrier barriers[2] = {};

  // Barrier: guest output SHADER_READ ??? TRANSFER_SRC
  barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barriers[0].srcAccessMask = kGuestOutputInternalAccessMask;
  barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barriers[0].oldLayout = kGuestOutputInternalLayout;
  barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[0].image = guest_output_image->image();
  barriers[0].subresourceRange = util::InitializeSubresourceRange();

  // Barrier: blit_image UNDEFINED ??? TRANSFER_DST
  barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[1].image = slot.blit_image;
  barriers[1].subresourceRange = util::InitializeSubresourceRange();

  dfn.vkCmdPipelineBarrier(slot.cmd,
      kGuestOutputInternalStageMask | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT,
      0, 0, nullptr, 0, nullptr, 2, barriers);

  // vkCmdBlitImage: A2B10G10R10 ??? R8G8B8A8 with GPU format conversion
  VkImageBlit blit_region = {};
  blit_region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  blit_region.srcSubresource.layerCount = 1;
  blit_region.srcOffsets[1] = {int32_t(w), int32_t(h), 1};
  blit_region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  blit_region.dstSubresource.layerCount = 1;
  blit_region.dstOffsets[1] = {int32_t(w), int32_t(h), 1};
  dfn.vkCmdBlitImage(slot.cmd,
      guest_output_image->image(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
      slot.blit_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      1, &blit_region, VK_FILTER_NEAREST);

  // Barrier: restore guest output, transition blit_image to TRANSFER_SRC
  barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barriers[0].dstAccessMask = kGuestOutputInternalAccessMask;
  barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barriers[0].newLayout = kGuestOutputInternalLayout;
  barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

  dfn.vkCmdPipelineBarrier(slot.cmd,
      VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT | kGuestOutputInternalStageMask,
      0, 0, nullptr, 0, nullptr, 2, barriers);

  // Copy blit_image ??? readback_buffer
  VkBufferImageCopy copy_region = {};
  copy_region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  copy_region.imageSubresource.layerCount = 1;
  copy_region.imageExtent = {w, h, 1};
  dfn.vkCmdCopyImageToBuffer(slot.cmd, slot.blit_image,
      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
      slot.readback_buffer, 1, &copy_region);

  // Host visibility barrier
  VkBufferMemoryBarrier buf_barrier = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  buf_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  buf_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  buf_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buf_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buf_barrier.buffer = slot.readback_buffer;
  buf_barrier.size = VK_WHOLE_SIZE;
  dfn.vkCmdPipelineBarrier(slot.cmd,
      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
      0, 0, nullptr, 1, &buf_barrier, 0, nullptr);

  if (dfn.vkEndCommandBuffer(slot.cmd) != VK_SUCCESS) {
    return newest >= 0;
  }

  // Submit; the image read is kept until the slot's next copy, which is
  // made only once this one is done.
  VkSubmitInfo submit_info = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit_info.commandBufferCount = 1;
  submit_info.pCommandBuffers = &slot.cmd;
  const uint64_t submission =
      guest_output_blit_completion_timeline_.GetUpcomingSubmission();
  const VkResult submit_result =
      guest_output_blit_completion_timeline_.AcquireFenceAndSubmit(
          vulkan_device_->queue_family_graphics_compute(), 0, 1,
          &submit_info);
  if (submit_result != VK_SUCCESS) {
    XELOGE("VulkanPresenter: Failed to submit GPU blit command buffer: {}",
           vk::to_string(vk::Result(submit_result)));
    return newest >= 0;
  }
  slot.source = std::move(guest_output_image);
  xe_readback_ring_submit(&gpu_blit_.ring, writable, submission);
  return newest >= 0;
}
#endif  // XENIA_LIBRETRO

#ifdef XENIA_LIBRETRO
bool VulkanPresenter::BlitGuestOutputToImage(
    VkImage (*target_for)(void*, uint32_t, uint32_t), void* target_data,
    uint32_t slot, uint32_t& width_out, uint32_t& height_out,
    GuestOutputUpscalerBlit* upscaler) {
  std::shared_ptr<GuestOutputImage> guest_output_image;
  xe_upscaler_frame upscaler_frame = {};
  {
    uint32_t guest_output_mailbox_index;
    auto guest_output_consumer_lease(
        ConsumeGuestOutput(guest_output_mailbox_index));
    if (guest_output_mailbox_index != UINT32_MAX) {
      guest_output_image =
          guest_output_images_[guest_output_mailbox_index].image;
      upscaler_frame =
          guest_output_upscaler_frames_[guest_output_mailbox_index];
    }
  }
  if (upscaler) {
    upscaler->frame = upscaler_frame;
    upscaler->frame.flags &= ~uint32_t(XE_UPSCALER_FRAME_VALID);
  }
  if (!guest_output_image) {
    return false;
  }
  const VkExtent2D extent = guest_output_image->extent();
  const uint32_t w = extent.width, h = extent.height;
  if (!w || !h) {
    return false;
  }
  // The slot's command buffer, its target and the image its last copy read
  // are free once that copy is done. The frontend drew the slot's frame
  // after it on the same queue and has said that frame is done, so it is;
  // nothing is touched without the fence saying so too.
  if (slot >= kGuestOutputBlitSlots) {
    return false;
  }
  GPUBlitResources::DirectSlot& direct_slot = gpu_blit_.direct_slots[slot];
  if (direct_slot.submitted &&
      guest_output_blit_completion_timeline_
              .UpdateAndGetCompletedSubmission() < direct_slot.submission) {
    return false;
  }
  direct_slot.submitted = false;
  direct_slot.source.reset();
  const VkImage target = target_for(target_data, w, h);
  if (target == VK_NULL_HANDLE) {
    return false;
  }
  // The frame's motion vectors and depth, when it has them and the frontend
  // has somewhere to put them
  VkImage upscaler_sources[2] = {guest_output_image->upscaler_motion(),
                                 guest_output_image->upscaler_depth()};
  VkImage upscaler_targets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
  const bool copy_upscaler_images =
      upscaler && upscaler->targets_for &&
      (upscaler_frame.flags & XE_UPSCALER_FRAME_VALID) &&
      guest_output_image->has_upscaler_images() &&
      upscaler->targets_for(upscaler->data, w, h, &upscaler_targets[0],
                            &upscaler_targets[1]) &&
      upscaler_targets[0] != VK_NULL_HANDLE &&
      upscaler_targets[1] != VK_NULL_HANDLE;

  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();
  if (direct_slot.cmd == VK_NULL_HANDLE) {
    if (direct_slot.cmd_pool == VK_NULL_HANDLE) {
      VkCommandPoolCreateInfo pool_info = {
          VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
      pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
      pool_info.queueFamilyIndex =
          vulkan_device_->queue_family_graphics_compute();
      if (dfn.vkCreateCommandPool(device, &pool_info, nullptr,
                                  &direct_slot.cmd_pool) != VK_SUCCESS) {
        direct_slot.cmd_pool = VK_NULL_HANDLE;
        return false;
      }
    }
    VkCommandBufferAllocateInfo alloc_info = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc_info.commandPool = direct_slot.cmd_pool;
    alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc_info.commandBufferCount = 1;
    if (dfn.vkAllocateCommandBuffers(device, &alloc_info, &direct_slot.cmd) !=
        VK_SUCCESS) {
      direct_slot.cmd = VK_NULL_HANDLE;
      return false;
    }
  }
  const VkCommandBuffer cmd = direct_slot.cmd;
  dfn.vkResetCommandPool(device, direct_slot.cmd_pool, 0);
  VkCommandBufferBeginInfo begin_info = {
      VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (dfn.vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
    return false;
  }

  VkImageMemoryBarrier barriers[2] = {};
  barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barriers[0].srcAccessMask = kGuestOutputInternalAccessMask;
  barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barriers[0].oldLayout = kGuestOutputInternalLayout;
  barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[0].image = guest_output_image->image();
  barriers[0].subresourceRange = util::InitializeSubresourceRange();
  // The frontend's previous read of the image is done: it waits on its
  // frame's sync index before the core is given the image again
  barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barriers[1].image = target;
  barriers[1].subresourceRange = util::InitializeSubresourceRange();
  dfn.vkCmdPipelineBarrier(
      cmd, kGuestOutputInternalStageMask | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);

  VkImageBlit blit_region = {};
  blit_region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  blit_region.srcSubresource.layerCount = 1;
  blit_region.srcOffsets[1] = {int32_t(w), int32_t(h), 1};
  blit_region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  blit_region.dstSubresource.layerCount = 1;
  blit_region.dstOffsets[1] = {int32_t(w), int32_t(h), 1};
  dfn.vkCmdBlitImage(cmd, guest_output_image->image(),
                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit_region,
                     VK_FILTER_NEAREST);

  barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  barriers[0].dstAccessMask = kGuestOutputInternalAccessMask;
  barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  barriers[0].newLayout = kGuestOutputInternalLayout;
  barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  dfn.vkCmdPipelineBarrier(
      cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
      kGuestOutputInternalStageMask | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
      0, 0, nullptr, 0, nullptr, 2, barriers);

  if (copy_upscaler_images) {
    // Written by the capture pass's compute shaders, kept in GENERAL
    VkImageMemoryBarrier upscaler_barriers[4] = {};
    for (uint32_t i = 0; i < 2; ++i) {
      VkImageMemoryBarrier& source_barrier = upscaler_barriers[i];
      source_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
      source_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      source_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      source_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
      source_barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
      source_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      source_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      source_barrier.image = upscaler_sources[i];
      source_barrier.subresourceRange = util::InitializeSubresourceRange();
      VkImageMemoryBarrier& target_barrier = upscaler_barriers[2 + i];
      target_barrier = source_barrier;
      target_barrier.srcAccessMask = 0;
      target_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      target_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      target_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      target_barrier.image = upscaler_targets[i];
    }
    dfn.vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 4,
        upscaler_barriers);
    VkImageCopy copy_region = {};
    copy_region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy_region.srcSubresource.layerCount = 1;
    copy_region.dstSubresource = copy_region.srcSubresource;
    copy_region.extent = {w, h, 1};
    for (uint32_t i = 0; i < 2; ++i) {
      dfn.vkCmdCopyImage(cmd, upscaler_sources[i], VK_IMAGE_LAYOUT_GENERAL,
                         upscaler_targets[i],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy_region);
      VkImageMemoryBarrier& target_barrier = upscaler_barriers[i];
      target_barrier = upscaler_barriers[2 + i];
      target_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      target_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      target_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      target_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    dfn.vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 2, upscaler_barriers);
  }

  if (dfn.vkEndCommandBuffer(cmd) != VK_SUCCESS) {
    return false;
  }
  {
    // Not awaited: the frontend draws the image in this same retro_run, on
    // the same queue, and what is submitted later runs later
    VkSubmitInfo submit_info = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &cmd;
    const uint64_t submission =
        guest_output_blit_completion_timeline_.GetUpcomingSubmission();
    const VkResult submit_result =
        guest_output_blit_completion_timeline_.AcquireFenceAndSubmit(
            vulkan_device_->queue_family_graphics_compute(), 0, 1,
            &submit_info);
    if (submit_result != VK_SUCCESS) {
      XELOGE("VulkanPresenter: Failed to submit the guest output blit: {}",
             vk::to_string(vk::Result(submit_result)));
      return false;
    }
    direct_slot.submission = submission;
    direct_slot.submitted = true;
    direct_slot.source = std::move(guest_output_image);
  }
  if (copy_upscaler_images) {
    upscaler->frame.flags |= XE_UPSCALER_FRAME_VALID;
  }
  width_out = w;
  height_out = h;
  return true;
}
#endif

bool VulkanPresenter::CaptureGuestOutput(RawImage& image_out) {
  std::shared_ptr<GuestOutputImage> guest_output_image;
  {
    uint32_t guest_output_mailbox_index;
    auto guest_output_consumer_lease(
        ConsumeGuestOutput(guest_output_mailbox_index));
    if (guest_output_mailbox_index != UINT32_MAX) {
      assert_true(guest_output_images_[guest_output_mailbox_index]
                      .ever_successfully_refreshed);
      guest_output_image =
          guest_output_images_[guest_output_mailbox_index].image;
    }
    // Incremented the reference count of the guest output image - safe to leave
    // the consumer critical section now.
  }
  if (!guest_output_image) {
    return false;
  }

  VkExtent2D image_extent = guest_output_image->extent();
  size_t pixel_count = size_t(image_extent.width) * image_extent.height;
  VkDeviceSize buffer_size = VkDeviceSize(sizeof(uint32_t) * pixel_count);
  VkBuffer buffer;
  VkDeviceMemory buffer_memory;
  if (!util::CreateDedicatedAllocationBuffer(
          vulkan_device_, buffer_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          util::MemoryPurpose::kReadback, buffer, buffer_memory)) {
    XELOGE("VulkanPresenter: Failed to create the guest output capture buffer");
    return false;
  }

  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();

  {
    VkCommandPoolCreateInfo command_pool_create_info;
    command_pool_create_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    command_pool_create_info.pNext = nullptr;
    command_pool_create_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    command_pool_create_info.queueFamilyIndex =
        vulkan_device_->queue_family_graphics_compute();
    VkCommandPool command_pool;
    if (dfn.vkCreateCommandPool(device, &command_pool_create_info, nullptr,
                                &command_pool) != VK_SUCCESS) {
      XELOGE(
          "VulkanPresenter: Failed to create the guest output capturing "
          "command pool");
      dfn.vkDestroyBuffer(device, buffer, nullptr);
      dfn.vkFreeMemory(device, buffer_memory, nullptr);
      return false;
    }

    VkCommandBufferAllocateInfo command_buffer_allocate_info;
    command_buffer_allocate_info.sType =
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    command_buffer_allocate_info.pNext = nullptr;
    command_buffer_allocate_info.commandPool = command_pool;
    command_buffer_allocate_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_buffer_allocate_info.commandBufferCount = 1;
    VkCommandBuffer command_buffer;
    if (dfn.vkAllocateCommandBuffers(device, &command_buffer_allocate_info,
                                     &command_buffer) != VK_SUCCESS) {
      XELOGE(
          "VulkanPresenter: Failed to allocate the guest output capturing "
          "command buffer");
      dfn.vkDestroyCommandPool(device, command_pool, nullptr);
      dfn.vkDestroyBuffer(device, buffer, nullptr);
      dfn.vkFreeMemory(device, buffer_memory, nullptr);
      return false;
    }

    VkCommandBufferBeginInfo command_buffer_begin_info;
    command_buffer_begin_info.sType =
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    command_buffer_begin_info.pNext = nullptr;
    command_buffer_begin_info.flags =
        VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    command_buffer_begin_info.pInheritanceInfo = nullptr;
    if (dfn.vkBeginCommandBuffer(command_buffer, &command_buffer_begin_info) !=
        VK_SUCCESS) {
      XELOGE(
          "VulkanPresenter: Failed to begin recording the guest output "
          "capturing command buffer");
      dfn.vkDestroyCommandPool(device, command_pool, nullptr);
      dfn.vkDestroyBuffer(device, buffer, nullptr);
      dfn.vkFreeMemory(device, buffer_memory, nullptr);
      return false;
    }

    VkImageMemoryBarrier image_memory_barrier;
    image_memory_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    image_memory_barrier.pNext = nullptr;
    image_memory_barrier.srcAccessMask = kGuestOutputInternalAccessMask;
    image_memory_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    image_memory_barrier.oldLayout = kGuestOutputInternalLayout;
    image_memory_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    image_memory_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    image_memory_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    image_memory_barrier.image = guest_output_image->image();
    image_memory_barrier.subresourceRange = util::InitializeSubresourceRange();
    dfn.vkCmdPipelineBarrier(command_buffer, kGuestOutputInternalStageMask,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &image_memory_barrier);

    VkBufferImageCopy buffer_image_copy = {};
    buffer_image_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    buffer_image_copy.imageSubresource.layerCount = 1;
    buffer_image_copy.imageExtent.width = image_extent.width;
    buffer_image_copy.imageExtent.height = image_extent.height;
    buffer_image_copy.imageExtent.depth = 1;
    dfn.vkCmdCopyImageToBuffer(command_buffer, guest_output_image->image(),
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1,
                               &buffer_image_copy);

    // A fence doesn't guarantee host visibility and availability.
    VkBufferMemoryBarrier buffer_memory_barrier;
    buffer_memory_barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    buffer_memory_barrier.pNext = nullptr;
    buffer_memory_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    buffer_memory_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    buffer_memory_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    buffer_memory_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    buffer_memory_barrier.buffer = buffer;
    buffer_memory_barrier.offset = 0;
    buffer_memory_barrier.size = VK_WHOLE_SIZE;
    std::swap(image_memory_barrier.srcAccessMask,
              image_memory_barrier.dstAccessMask);
    std::swap(image_memory_barrier.oldLayout, image_memory_barrier.newLayout);
    dfn.vkCmdPipelineBarrier(
        command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_HOST_BIT | kGuestOutputInternalStageMask, 0, 0,
        nullptr, 1, &buffer_memory_barrier, 1, &image_memory_barrier);

    if (dfn.vkEndCommandBuffer(command_buffer) != VK_SUCCESS) {
      XELOGE(
          "VulkanPresenter: Failed to end recording the guest output capturing "
          "command buffer");
      dfn.vkDestroyCommandPool(device, command_pool, nullptr);
      dfn.vkDestroyBuffer(device, buffer, nullptr);
      dfn.vkFreeMemory(device, buffer_memory, nullptr);
      return false;
    }

    {
      VulkanGPUCompletionTimeline completion_timeline(vulkan_device_,
                                                      "guest-capture");
      VkSubmitInfo submit_info = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
      submit_info.commandBufferCount = 1;
      submit_info.pCommandBuffers = &command_buffer;
      const VkResult submit_result = completion_timeline.AcquireFenceAndSubmit(
          vulkan_device_->queue_family_graphics_compute(), 0, 1, &submit_info);
      if (submit_result != VK_SUCCESS) {
        XELOGE(
            "VulkanPresenter: Failed to submit the guest output capturing "
            "command buffer: {}",
            vk::to_string(vk::Result(submit_result)));
        dfn.vkDestroyCommandPool(device, command_pool, nullptr);
        dfn.vkDestroyBuffer(device, buffer, nullptr);
        dfn.vkFreeMemory(device, buffer_memory, nullptr);
        return false;
      }
      // Destroying the completion timeline causes the submission to be awaited.
    }

    dfn.vkDestroyCommandPool(device, command_pool, nullptr);
  }

  // Don't need the buffer anymore, just its memory.
  dfn.vkDestroyBuffer(device, buffer, nullptr);

  void* mapping;
  if (dfn.vkMapMemory(device, buffer_memory, 0, VK_WHOLE_SIZE, 0, &mapping) !=
      VK_SUCCESS) {
    XELOGE("VulkanPresenter: Failed to map the guest output capture memory");
    dfn.vkFreeMemory(device, buffer_memory, nullptr);
    return false;
  }

  image_out.width = image_extent.width;
  image_out.height = image_extent.height;
  image_out.stride = sizeof(uint32_t) * image_extent.width;
  image_out.data.resize(size_t(buffer_size));
  uint32_t* image_out_pixels =
      reinterpret_cast<uint32_t*>(image_out.data.data());
  for (size_t i = 0; i < pixel_count; ++i) {
    image_out_pixels[i] = Packed10bpcRGBTo8bpcBytes(
        reinterpret_cast<const uint32_t*>(mapping)[i]);
  }

  // Unmapping will be done by freeing.
  dfn.vkFreeMemory(device, buffer_memory, nullptr);

  return true;
}

bool VulkanPresenter::RefreshGuestOutputImpl(
    uint32_t mailbox_index, uint32_t frontbuffer_width,
    uint32_t frontbuffer_height,
    GuestOutputRefresher refresher, void* refresher_data,
    bool& is_8bpc_out_ref) {
  assert_not_zero(frontbuffer_width);
  assert_not_zero(frontbuffer_height);
  VkExtent2D max_framebuffer_extent =
      util::GetMax2DFramebufferExtent(vulkan_device_->properties());
  if (frontbuffer_width > max_framebuffer_extent.width ||
      frontbuffer_height > max_framebuffer_extent.height) {
    // Writing the guest output isn't supposed to rescale, and a guest texture
    // exceeding the maximum size won't be loadable anyway.
    return false;
  }

  if (!EnsureGuestOutputImage(mailbox_index, frontbuffer_width,
                              frontbuffer_height)) {
    return false;
  }
  GuestOutputImageInstance& image_instance =
      guest_output_images_[mailbox_index];
  // Until the refresher says otherwise, the picture has no motion or depth.
  guest_output_upscaler_frames_[mailbox_index] = {};

  VulkanGuestOutputRefreshContext context(
      is_8bpc_out_ref, image_instance.image->image(),
      image_instance.image->view(), image_instance.version,
      image_instance.ever_successfully_refreshed);
  bool refresher_succeeded = refresher(refresher_data, context);
  if (refresher_succeeded) {
    image_instance.ever_successfully_refreshed = true;
  }
  // Even if the refresher has returned false, it still might have submitted
  // some commands referencing the image. It's better to put an excessive
  // signal and wait slightly longer, for nothing important, while shutting down
  // than to destroy the image while it's still in use.
  image_instance.last_refresher_submission =
      guest_output_image_refresher_completion_timeline_.GetUpcomingSubmission();
  // No need to make the refresher signal the fence by itself - signal it here
  // instead to have more control:
  // "Fence signal operations that are defined by vkQueueSubmit additionally
  //  include in the first synchronization scope all commands that occur earlier
  //  in submission order."
  const VkResult submit_result =
      guest_output_image_refresher_completion_timeline_.AcquireFenceAndSubmit(
          vulkan_device_->queue_family_graphics_compute(), 0, 0, nullptr);
  if (submit_result != VK_SUCCESS) {
    XELOGE(
        "VulkanPresenter: Failed to submit the guest output image refresh "
        "fence signal: {}",
        vk::to_string(vk::Result(submit_result)));
  }
  return refresher_succeeded;
}

bool VulkanPresenter::EnsureGuestOutputImage(uint32_t mailbox_index,
                                             uint32_t width, uint32_t height) {
  GuestOutputImageInstance& image_instance =
      guest_output_images_[mailbox_index];
  if (image_instance.image &&
      (image_instance.image->extent().width != width ||
       image_instance.image->extent().height != height ||
       (guest_output_upscaler_images_wanted_ &&
        !image_instance.image->has_upscaler_images()))) {
    guest_output_image_refresher_completion_timeline_
        .AwaitSubmissionAndUpdateCompleted(
            image_instance.last_refresher_submission);
    image_instance.image.reset();
  }
  if (!image_instance.image) {
    std::unique_ptr<GuestOutputImage> new_image = GuestOutputImage::Create(
        vulkan_device_, width, height, guest_output_upscaler_images_wanted_);
    if (!new_image) {
      return false;
    }
    image_instance.SetToNewImage(std::move(new_image),
                                 guest_output_image_next_version_++);
  }
  return true;
}

#ifdef XENIA_LIBRETRO
bool VulkanPresenter::AcquireWritableGuestOutputUpscalerImages(
    uint32_t width, uint32_t height, GuestOutputUpscalerImages& images_out) {
  if (!width || !height) {
    return false;
  }
  const VkExtent2D max_extent =
      util::GetMax2DFramebufferExtent(vulkan_device_->properties());
  if (width > max_extent.width || height > max_extent.height) {
    return false;
  }
  guest_output_upscaler_images_wanted_ = true;
  const uint32_t mailbox_index = guest_output_mailbox_writable();
  if (!EnsureGuestOutputImage(mailbox_index, width, height)) {
    return false;
  }
  const GuestOutputImageInstance& image_instance =
      guest_output_images_[mailbox_index];
  images_out.motion = image_instance.image->upscaler_motion();
  images_out.depth = image_instance.image->upscaler_depth();
  images_out.motion_view = image_instance.image->upscaler_motion_view();
  images_out.depth_view = image_instance.image->upscaler_depth_view();
  images_out.version = image_instance.version;
  return true;
}
#endif

VulkanPresenter::GuestOutputImage::~GuestOutputImage() {
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();
  if (upscaler_motion_view_ != VK_NULL_HANDLE) {
    dfn.vkDestroyImageView(device, upscaler_motion_view_, nullptr);
  }
  if (upscaler_motion_ != VK_NULL_HANDLE) {
    dfn.vkDestroyImage(device, upscaler_motion_, nullptr);
  }
  if (upscaler_motion_memory_ != VK_NULL_HANDLE) {
    dfn.vkFreeMemory(device, upscaler_motion_memory_, nullptr);
  }
  if (upscaler_depth_view_ != VK_NULL_HANDLE) {
    dfn.vkDestroyImageView(device, upscaler_depth_view_, nullptr);
  }
  if (upscaler_depth_ != VK_NULL_HANDLE) {
    dfn.vkDestroyImage(device, upscaler_depth_, nullptr);
  }
  if (upscaler_depth_memory_ != VK_NULL_HANDLE) {
    dfn.vkFreeMemory(device, upscaler_depth_memory_, nullptr);
  }
  if (view_ != VK_NULL_HANDLE) {
    dfn.vkDestroyImageView(device, view_, nullptr);
  }
  if (image_ != VK_NULL_HANDLE) {
    dfn.vkDestroyImage(device, image_, nullptr);
  }
  if (memory_ != VK_NULL_HANDLE) {
    dfn.vkFreeMemory(device, memory_, nullptr);
  }
}

bool VulkanPresenter::GuestOutputImage::Initialize() {
  VkImageCreateInfo image_create_info;
  image_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_create_info.pNext = nullptr;
  image_create_info.flags = 0;
  image_create_info.imageType = VK_IMAGE_TYPE_2D;
  image_create_info.format = kGuestOutputFormat;
  image_create_info.extent.width = extent_.width;
  image_create_info.extent.height = extent_.height;
  image_create_info.extent.depth = 1;
  image_create_info.mipLevels = 1;
  image_create_info.arrayLayers = 1;
  image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_create_info.usage =
      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
  image_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  image_create_info.queueFamilyIndexCount = 0;
  image_create_info.pQueueFamilyIndices = nullptr;
  image_create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!ui::vulkan::util::CreateDedicatedAllocationImage(
          vulkan_device_, image_create_info,
          ui::vulkan::util::MemoryPurpose::kDeviceLocal, image_, memory_)) {
    XELOGE("VulkanPresenter: Failed to create a guest output image");
    return false;
  }

  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();

  VkImageViewCreateInfo image_view_create_info;
  image_view_create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  image_view_create_info.pNext = nullptr;
  image_view_create_info.flags = 0;
  image_view_create_info.image = image_;
  image_view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  image_view_create_info.format = kGuestOutputFormat;
  image_view_create_info.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
  image_view_create_info.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
  image_view_create_info.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
  image_view_create_info.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
  image_view_create_info.subresourceRange.aspectMask =
      VK_IMAGE_ASPECT_COLOR_BIT;
  image_view_create_info.subresourceRange.baseMipLevel = 0;
  image_view_create_info.subresourceRange.levelCount = 1;
  image_view_create_info.subresourceRange.baseArrayLayer = 0;
  image_view_create_info.subresourceRange.layerCount = 1;
  if (dfn.vkCreateImageView(device, &image_view_create_info, nullptr, &view_) !=
      VK_SUCCESS) {
    XELOGE("VulkanPresenter: Failed to create a guest output image view");
    return false;
  }

  return true;
}

bool VulkanPresenter::GuestOutputImage::InitializeUpscalerImages() {
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();
  struct {
    VkFormat format;
    VkImage* image;
    VkDeviceMemory* memory;
    VkImageView* view;
  } const images[] = {
      {kUpscalerMotionFormat, &upscaler_motion_, &upscaler_motion_memory_,
       &upscaler_motion_view_},
      {kUpscalerDepthFormat, &upscaler_depth_, &upscaler_depth_memory_,
       &upscaler_depth_view_},
  };
  for (const auto& entry : images) {
    VkImageCreateInfo image_create_info = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_create_info.imageType = VK_IMAGE_TYPE_2D;
    image_create_info.format = entry.format;
    image_create_info.extent.width = extent_.width;
    image_create_info.extent.height = extent_.height;
    image_create_info.extent.depth = 1;
    image_create_info.mipLevels = 1;
    image_create_info.arrayLayers = 1;
    image_create_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_create_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_create_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT |
                              VK_IMAGE_USAGE_STORAGE_BIT;
    image_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_create_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!ui::vulkan::util::CreateDedicatedAllocationImage(
            vulkan_device_, image_create_info,
            ui::vulkan::util::MemoryPurpose::kDeviceLocal, *entry.image,
            *entry.memory)) {
      XELOGE("VulkanPresenter: Failed to create an upscaler input image");
      return false;
    }
    VkImageViewCreateInfo view_create_info = {
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_create_info.image = *entry.image;
    view_create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_create_info.format = entry.format;
    view_create_info.subresourceRange = util::InitializeSubresourceRange();
    if (dfn.vkCreateImageView(device, &view_create_info, nullptr,
                              entry.view) != VK_SUCCESS) {
      XELOGE("VulkanPresenter: Failed to create an upscaler input image view");
      return false;
    }
  }
  return true;
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe
