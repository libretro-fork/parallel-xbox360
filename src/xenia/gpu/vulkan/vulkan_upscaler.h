// The frontend's temporal upscaler on Vulkan: the capture pass of
// gpu/upscaler_scene.h. The two capture pipelines are made at
// initialization; nothing is compiled or allocated while a title draws.

#ifndef XENIA_GPU_VULKAN_VULKAN_UPSCALER_H_
#define XENIA_GPU_VULKAN_VULKAN_UPSCALER_H_

#include <cstdint>

#include "xenia/gpu/upscaler_scene.h"
#include "xenia/gpu/vulkan/vulkan_render_target_cache.h"
#include "xenia/ui/vulkan/vulkan_presenter.h"

namespace xe {
namespace gpu {
namespace vulkan {

class VulkanCommandProcessor;

class VulkanUpscaler final : public UpscalerScene {
 public:
  // Sets of the output images' descriptors, one a frame in flight.
  static constexpr uint32_t kMaxFramesInFlight = 3;

  VulkanUpscaler(VulkanCommandProcessor& command_processor,
                 const RegisterFile& register_file, const Memory& memory);
  ~VulkanUpscaler() override;

  // False leaves the upscaler off for this device or render target path;
  // nothing else fails with it.
  bool Initialize(VulkanRenderTargetCache& render_target_cache);
  void Shutdown();

  // In a guest output refresh of @width x @height into the image of
  // @image_version: what the picture is handed over with, and the next
  // frame begins.
  void OnSwap(ui::vulkan::VulkanPresenter& presenter, uint64_t image_version,
              uint32_t width, uint32_t height);

 protected:
  bool AcquireCapture(ui::Presenter* presenter, uint32_t depth_key,
                      uint32_t width, uint32_t height,
                      CaptureSource& source_out) override;
  bool RunCapture(const CaptureSource& source,
                  const xe_upscaler_capture* capture, bool first_write,
                  uint32_t dispatch_width, uint32_t dispatch_height) override;

 private:
  VulkanCommandProcessor& command_processor_;
  VulkanRenderTargetCache* vulkan_render_target_cache_ = nullptr;

  VkDescriptorSetLayout output_set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool output_set_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet output_sets_[kMaxFramesInFlight] = {};
  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkPipeline pipeline_multisampled_ = VK_NULL_HANDLE;

  // Of the capture acquired last.
  ui::vulkan::VulkanPresenter::GuestOutputUpscalerImages capture_images_ = {};
  VkDescriptorSet capture_source_set_ = VK_NULL_HANDLE;
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_VULKAN_UPSCALER_H_
