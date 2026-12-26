/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_VULKAN_VULKAN_GPU_COMPLETION_TIMELINE_H_
#define XENIA_UI_VULKAN_VULKAN_GPU_COMPLETION_TIMELINE_H_

#include "xenia/base/assert.h"
#include "xenia/ui/gpu_completion_timeline.h"
#include "xenia/ui/vulkan/vulkan_device.h"

#include "libretro/core_submitted.h"

namespace xe {
namespace ui {
namespace vulkan {

class VulkanGPUCompletionTimeline : public GPUCompletionTimeline {
 public:
  explicit VulkanGPUCompletionTimeline(VulkanDevice* const vulkan_device,
                                       const char* const name = "")
      : vulkan_device_(vulkan_device), name_(name) {}

  const char* name() const { return name_; }
  size_t pending_submission_count() const {
    return fences_.count - fences_completed_;
  }
  uint64_t front_pending_submission() const {
    return pending_submission_count()
               ? xe_submitted_at(&fences_, fences_completed_)->submission
               : 0;
  }

  VulkanGPUCompletionTimeline(const VulkanGPUCompletionTimeline&) = delete;
  VulkanGPUCompletionTimeline& operator=(const VulkanGPUCompletionTimeline&) =
      delete;
  VulkanGPUCompletionTimeline(VulkanGPUCompletionTimeline&&) = delete;
  VulkanGPUCompletionTimeline& operator=(VulkanGPUCompletionTimeline&&) =
      delete;

  ~VulkanGPUCompletionTimeline();

  // Advances to the next submission if this one was made. Also updates the
  // completed submission in order to use fences again if this completion
  // timeline is used without regular checks or waits (for instance, if it's
  // supplementary to another one, and awaited only before destroying
  // something).
  VkResult AcquireFenceAndSubmit(uint32_t queue_family_index,
                                 uint32_t queue_index, uint32_t submit_count,
                                 const VkSubmitInfo* submits);

  void UpdateCompletedSubmission() override;

 protected:
  void AwaitSubmissionImpl(uint64_t awaited_submission) override;

 private:
  VulkanDevice* const vulkan_device_;
  const char* const name_;

  // In the order of the submissions. Those in front, as many as
  // fences_completed_, are done and can be used again.
  xe_submitted_queue fences_ = {};
  uint32_t fences_completed_ = 0;
};

}  // namespace vulkan
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_VULKAN_VULKAN_GPU_COMPLETION_TIMELINE_H_
