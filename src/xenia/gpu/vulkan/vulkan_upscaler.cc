#include "xenia/gpu/vulkan/vulkan_upscaler.h"

#include "xenia/base/logging.h"
#include "xenia/gpu/vulkan/vulkan_command_processor.h"
#include "xenia/ui/vulkan/vulkan_util.h"

namespace xe {
namespace gpu {
namespace vulkan {

// Checked-in SPIR-V of shaders/upscaler_capture.cs.glsl.
namespace shaders {
#include "xenia/gpu/shaders/bytecode/vulkan_spirv/upscaler_capture_cs.h"
#include "xenia/gpu/shaders/bytecode/vulkan_spirv/upscaler_capture_ms_cs.h"
}  // namespace shaders

static_assert(sizeof(xe_upscaler_capture) == 128,
              "The capture shader's push constants are 128 bytes");
VulkanUpscaler::VulkanUpscaler(VulkanCommandProcessor& command_processor,
                               const RegisterFile& register_file,
                               const Memory& memory)
    : UpscalerScene(register_file, memory, false),
      command_processor_(command_processor) {}

VulkanUpscaler::~VulkanUpscaler() { Shutdown(); }

bool VulkanUpscaler::Initialize(VulkanRenderTargetCache& render_target_cache) {
  Shutdown();
  const ui::vulkan::VulkanDevice* const vulkan_device =
      command_processor_.GetVulkanDevice();
  // The scene's depth is read from a host render target, and the motion
  // vectors are a two-channel float storage image.
  if (!vulkan_device->properties().shaderStorageImageExtendedFormats ||
      !InitializeScene(render_target_cache)) {
    return false;
  }
  vulkan_render_target_cache_ = &render_target_cache;
  const ui::vulkan::VulkanDevice::Functions& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();

  VkDescriptorSetLayoutBinding output_bindings[2] = {};
  for (uint32_t i = 0; i < 2; ++i) {
    output_bindings[i].binding = i;
    output_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    output_bindings[i].descriptorCount = 1;
    output_bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo output_layout_info = {
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  output_layout_info.bindingCount = 2;
  output_layout_info.pBindings = output_bindings;
  if (dfn.vkCreateDescriptorSetLayout(device, &output_layout_info, nullptr,
                                      &output_set_layout_) != VK_SUCCESS) {
    Shutdown();
    return false;
  }
  VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                    2 * kMaxFramesInFlight};
  VkDescriptorPoolCreateInfo pool_info = {
      VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = kMaxFramesInFlight;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &pool_size;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr,
                                 &output_set_pool_) != VK_SUCCESS) {
    Shutdown();
    return false;
  }
  VkDescriptorSetAllocateInfo set_info = {
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  set_info.descriptorPool = output_set_pool_;
  set_info.descriptorSetCount = 1;
  set_info.pSetLayouts = &output_set_layout_;
  for (VkDescriptorSet& output_set : output_sets_) {
    if (dfn.vkAllocateDescriptorSets(device, &set_info, &output_set) !=
        VK_SUCCESS) {
      Shutdown();
      return false;
    }
  }

  const VkDescriptorSetLayout set_layouts[2] = {
      render_target_cache.upscaler_depth_source_layout(), output_set_layout_};
  VkPushConstantRange push_constant_range = {
      VK_SHADER_STAGE_COMPUTE_BIT, 0, uint32_t(sizeof(xe_upscaler_capture))};
  VkPipelineLayoutCreateInfo pipeline_layout_info = {
      VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 2;
  pipeline_layout_info.pSetLayouts = set_layouts;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push_constant_range;
  if (dfn.vkCreatePipelineLayout(device, &pipeline_layout_info, nullptr,
                                 &pipeline_layout_) != VK_SUCCESS) {
    Shutdown();
    return false;
  }
  pipeline_ = ui::vulkan::util::CreateComputePipeline(
      vulkan_device, pipeline_layout_, shaders::upscaler_capture_cs,
      sizeof(shaders::upscaler_capture_cs));
  pipeline_multisampled_ = ui::vulkan::util::CreateComputePipeline(
      vulkan_device, pipeline_layout_, shaders::upscaler_capture_ms_cs,
      sizeof(shaders::upscaler_capture_ms_cs));
  if (pipeline_ == VK_NULL_HANDLE ||
      pipeline_multisampled_ == VK_NULL_HANDLE) {
    XELOGE("VulkanUpscaler: failed to create the capture pipelines");
    Shutdown();
    return false;
  }
  SetReady(true);
  return true;
}

void VulkanUpscaler::Shutdown() {
  if (vulkan_render_target_cache_) {
    const ui::vulkan::VulkanDevice* const vulkan_device =
        command_processor_.GetVulkanDevice();
    const ui::vulkan::VulkanDevice::Functions& dfn =
        vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyPipeline, device,
                                           pipeline_multisampled_);
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyPipeline, device,
                                           pipeline_);
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyPipelineLayout, device,
                                           pipeline_layout_);
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyDescriptorPool, device,
                                           output_set_pool_);
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyDescriptorSetLayout,
                                           device, output_set_layout_);
    vulkan_render_target_cache_ = nullptr;
  }
  for (VkDescriptorSet& output_set : output_sets_) {
    output_set = VK_NULL_HANDLE;
  }
  ShutdownScene();
}

bool VulkanUpscaler::AcquireCapture(ui::Presenter* presenter,
                                    uint32_t depth_key, uint32_t width,
                                    uint32_t height,
                                    CaptureSource& source_out) {
  if (!presenter ||
      !static_cast<ui::vulkan::VulkanPresenter*>(presenter)
           ->AcquireWritableGuestOutputUpscalerImages(width, height,
                                                      capture_images_)) {
    return false;
  }
  if (!vulkan_render_target_cache_->UseDepthAsUpscalerSource(
          depth_key, capture_source_set_, source_out.width, source_out.height,
          source_out.scale_x, source_out.scale_y, source_out.multisampled)) {
    return false;
  }
  source_out.images_version = capture_images_.version;
  return true;
}

bool VulkanUpscaler::RunCapture(const CaptureSource& source,
                                const xe_upscaler_capture* capture,
                                bool first_write, uint32_t dispatch_width,
                                uint32_t dispatch_height) {
  const ui::vulkan::VulkanPresenter::GuestOutputUpscalerImages& images =
      capture_images_;
  const ui::vulkan::VulkanDevice* const vulkan_device =
      command_processor_.GetVulkanDevice();
  const VkDescriptorSet output_set = output_sets_[uint32_t(
      command_processor_.GetCurrentFrame() % kMaxFramesInFlight)];
  if (first_write) {
    VkDescriptorImageInfo image_infos[2] = {};
    image_infos[0].imageView = images.motion_view;
    image_infos[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    image_infos[1].imageView = images.depth_view;
    image_infos[1].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkWriteDescriptorSet writes[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
      writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[i].dstSet = output_set;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      writes[i].pImageInfo = &image_infos[i];
    }
    vulkan_device->functions().vkUpdateDescriptorSets(vulkan_device->device(),
                                                      2, writes, 0, nullptr);
    // Whatever read them last (the copy to the frontend's frame, three
    // pictures ago) is done with them; all of both is written anew.
    for (VkImage image : {images.motion, images.depth}) {
      command_processor_.PushImageMemoryBarrier(
          image, ui::vulkan::util::InitializeSubresourceRange(),
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
          VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
          VK_IMAGE_LAYOUT_GENERAL);
    }
  } else if (capture) {
    // Passes of one frame write the same images one after another.
    for (VkImage image : {images.motion, images.depth}) {
      command_processor_.PushImageMemoryBarrier(
          image, ui::vulkan::util::InitializeSubresourceRange(),
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
          VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL,
          VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED,
          VK_QUEUE_FAMILY_IGNORED, false);
    }
  }
  // (the barriers stand without a pass: the images are in GENERAL either
  // way, and nothing of the frame is in them)
  command_processor_.SubmitBarriers(true);
  if (!capture) {
    return false;
  }
  command_processor_.BindExternalComputePipeline(
      source.multisampled ? pipeline_multisampled_ : pipeline_);
  DeferredCommandBuffer& command_buffer =
      command_processor_.deferred_command_buffer();
  const VkDescriptorSet sets[2] = {capture_source_set_, output_set};
  command_buffer.CmdVkBindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE,
                                         pipeline_layout_, 0, 2, sets, 0,
                                         nullptr);
  command_buffer.CmdVkPushConstants(pipeline_layout_,
                                    VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                    sizeof(*capture), capture);
  command_buffer.CmdVkDispatch((dispatch_width + 7) / 8,
                               (dispatch_height + 7) / 8, 1);
  return true;
}

void VulkanUpscaler::OnSwap(ui::vulkan::VulkanPresenter& presenter,
                            uint64_t image_version, uint32_t width,
                            uint32_t height) {
  presenter.SetWritableGuestOutputUpscalerFrame(
      NextFrame(image_version, width, height));
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe
