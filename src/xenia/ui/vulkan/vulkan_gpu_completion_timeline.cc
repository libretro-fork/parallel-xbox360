/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/vulkan/vulkan_gpu_completion_timeline.h"

#include <algorithm>
#include <iterator>

#include "xenia/base/assert.h"
#include "xenia/base/logging.h"

namespace xe {
namespace ui {
namespace vulkan {

VulkanGPUCompletionTimeline::~VulkanGPUCompletionTimeline() {
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();
  if (pending_submission_count()) {
    const xe_submitted* const last =
        xe_submitted_at(&fences_, fences_.count - 1);
    const VkFence fence = VkFence(last->handle);
    if (dfn.vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX) ==
        VK_ERROR_DEVICE_LOST) {
      XELOGE(
          "VulkanGPUCompletionTimeline[{}]: DEVICE_LOST waiting on final "
          "submission {} during destruction ({} fences pending)",
          name_, last->submission, pending_submission_count());
      if (vulkan_device_->SetLost()) {
        vulkan_device_->LogFaultInfo();
      }
    }
  }
  xe_submitted entry;
  while (xe_submitted_take(&fences_, UINT64_MAX, &entry)) {
    dfn.vkDestroyFence(device, VkFence(entry.handle), nullptr);
  }
  xe_submitted_free(&fences_);
}

VkResult VulkanGPUCompletionTimeline::AcquireFenceAndSubmit(
    const uint32_t queue_family_index, const uint32_t queue_index,
    const uint32_t submit_count, const VkSubmitInfo* const submits) {
  const VulkanDevice::Functions& dfn = vulkan_device_->functions();
  const VkDevice device = vulkan_device_->device();

  // Reuse fences if completion was not awaited or updated explicitly.
  UpdateAndGetCompletedSubmission();

  VkFence fence = VK_NULL_HANDLE;
  if (fences_completed_) {
    xe_submitted entry;
    xe_submitted_take(&fences_, UINT64_MAX, &entry);
    --fences_completed_;
    fence = VkFence(entry.handle);
    const VkResult fence_reset_result = dfn.vkResetFences(device, 1, &fence);
    if (fence_reset_result != VK_SUCCESS) {
      XELOGE("Failed to reset a Vulkan fence: {}",
             vk::to_string(vk::Result(fence_reset_result)));
      dfn.vkDestroyFence(device, fence, nullptr);
      fence = VK_NULL_HANDLE;
    }
  }
  if (fence == VK_NULL_HANDLE) {
    const VkFenceCreateInfo fence_create_info = {
        VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    const VkResult fence_create_result =
        dfn.vkCreateFence(device, &fence_create_info, nullptr, &fence);
    if (fence_create_result != VK_SUCCESS) {
      XELOGE("Failed to create a Vulkan fence: {}",
             vk::to_string(vk::Result(fence_create_result)));
      return fence_create_result;
    }
  }

  // Before submitting, as it must be known afterwards.
  VkResult submit_result = VK_ERROR_OUT_OF_HOST_MEMORY;
  if (xe_submitted_reserve(&fences_, 1)) {
    const VulkanDevice::Queue::Acquisition queue_acquisition =
        vulkan_device_->AcquireQueue(queue_family_index, queue_index);
    submit_result = vulkan_device_->SubmitAndUpdateLost(
        queue_acquisition.queue(), submit_count, submits, fence);
  }
  if (submit_result != VK_SUCCESS) {
    dfn.vkDestroyFence(device, fence, nullptr);
    return submit_result;
  }
  xe_submitted_put(&fences_, GetUpcomingSubmission(), uint64_t(fence), 0);
  IncrementUpcomingSubmission();
  return VK_SUCCESS;
}

void VulkanGPUCompletionTimeline::UpdateCompletedSubmission() {
  while (pending_submission_count()) {
    const xe_submitted* const entry =
        xe_submitted_at(&fences_, fences_completed_);
    const VkResult fence_status = vulkan_device_->functions().vkGetFenceStatus(
        vulkan_device_->device(), VkFence(entry->handle));
    if (fence_status != VK_SUCCESS) {
      // Not ready, or an error.
      if (fence_status == VK_ERROR_DEVICE_LOST) {
        XELOGE(
            "VulkanGPUCompletionTimeline[{}]: DEVICE_LOST polling fence for "
            "submission {} ({} fences pending)",
            name_, entry->submission, pending_submission_count());
        if (vulkan_device_->SetLost()) {
          vulkan_device_->LogFaultInfo();
        }
      }
      break;
    }
    SetCompletedSubmission(entry->submission);
    ++fences_completed_;
  }
}

void VulkanGPUCompletionTimeline::AwaitSubmissionImpl(
    const uint64_t awaited_submission) {
  // According to the Vulkan 1.4.335 specification:
  // "The first synchronization scope includes every batch submitted in the same
  // queue submission command. Fence signal operations that are defined by
  // vkQueueSubmit or vkQueueSubmit2 additionally include in the first
  // synchronization scope all commands that occur earlier in submission order.
  // Fence signal operations that are defined by vkQueueSubmit or vkQueueSubmit2
  // or vkQueueBindSparse additionally include in the first synchronization
  // scope any semaphore and fence signal operations that occur earlier in
  // signal operation order."
  uint32_t end = fences_completed_;
  while (end < fences_.count &&
         xe_submitted_at(&fences_, end)->submission <= awaited_submission) {
    ++end;
  }
  if (end != fences_completed_) {
    const xe_submitted* const last = xe_submitted_at(&fences_, end - 1);
    const VkFence fence = VkFence(last->handle);
    const VkResult fence_wait_result =
        vulkan_device_->functions().vkWaitForFences(
            vulkan_device_->device(), 1, &fence, VK_TRUE, UINT64_MAX);
    if (fence_wait_result != VK_SUCCESS) {
      XELOGE(
          "VulkanGPUCompletionTimeline[{}]: vkWaitForFences -> {} (awaited "
          "submission {}, last-pending {}, {} fences pending)",
          name_, vk::to_string(vk::Result(fence_wait_result)),
          awaited_submission, last->submission, pending_submission_count());
      if (fence_wait_result == VK_ERROR_DEVICE_LOST) {
        if (vulkan_device_->SetLost()) {
          vulkan_device_->LogFaultInfo();
        }
      }
      return;
    }
    fences_completed_ = end;
  }
  if (GetCompletedSubmissionFromLastUpdate() < awaited_submission) {
    SetCompletedSubmission(awaited_submission);
  }
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe
