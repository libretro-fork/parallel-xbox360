// The frontend's temporal upscaler on Vulkan (libretro/core_upscaler.h):
// scene draws are jittered and a few of their vertices followed from frame
// to frame, and when the scene is resolved its depth and the motion read
// off it are written beside the picture the frontend is given.
//
// Host render targets only. The two capture pipelines are made at
// initialization; nothing is compiled or allocated while a title draws.

#ifndef XENIA_GPU_VULKAN_VULKAN_UPSCALER_H_
#define XENIA_GPU_VULKAN_VULKAN_UPSCALER_H_

#include <cstdint>

#include "libretro/core_upscaler.h"
#include "xenia/gpu/draw_util.h"
#include "xenia/gpu/primitive_processor.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/shader.h"
#include "xenia/gpu/shader_interpreter.h"
#include "xenia/gpu/vulkan/vulkan_render_target_cache.h"
#include "xenia/memory.h"
#include "xenia/ui/vulkan/vulkan_presenter.h"

namespace xe {
namespace gpu {
namespace vulkan {

class VulkanCommandProcessor;

class VulkanUpscaler {
 public:
  // Sets of the output images' descriptors, one a frame in flight.
  static constexpr uint32_t kMaxFramesInFlight = 3;

  VulkanUpscaler(VulkanCommandProcessor& command_processor,
                 const RegisterFile& register_file, const Memory& memory);
  ~VulkanUpscaler();

  // False leaves the upscaler off for this device or render target path;
  // nothing else fails with it.
  bool Initialize(VulkanRenderTargetCache& render_target_cache);
  void Shutdown();

  // Frames are being drawn for the upscaler.
  bool active() const { return active_; }

  // A draw, with its viewport known and before its system constants are
  // written: a scene draw has @viewport_info moved by the frame's jitter,
  // and may leave its probes.
  void OnDraw(const Shader& vertex_shader, const Shader* pixel_shader,
              reg::RB_DEPTHCONTROL normalized_depth_control,
              bool primitive_polygonal,
              const PrimitiveProcessor::ProcessingResult& primitive_result,
              uint32_t draw_scale_x, uint32_t draw_scale_y,
              draw_util::ViewportInfo& viewport_info) {
    if (active_) {
      DrawActive(vertex_shader, pixel_shader, normalized_depth_control,
                 primitive_polygonal, primitive_result, draw_scale_x,
                 draw_scale_y, viewport_info);
    }
  }
  // A resolve, before it copies or clears anything. Submission open.
  void OnResolve(ui::Presenter* presenter) {
    if (active_ && pass_draws_) {
      ResolveActive(presenter);
    }
  }
  // In a guest output refresh of @width x @height into the image of
  // @image_version: what the picture is handed over with, and the next
  // frame begins.
  void OnSwap(ui::vulkan::VulkanPresenter& presenter, uint64_t image_version,
              uint32_t width, uint32_t height);

 private:
  class PositionSink final : public ShaderInterpreter::ExportSink {
   public:
    void Export(ucode::ExportRegister export_register, const float* value,
                uint32_t value_mask) override;
    void Reset() {
      written_ = 0;
      killed_ = false;
    }
    bool complete() const { return written_ == 0b1111 && !killed_; }
    const float* position() const { return position_; }

   private:
    float position_[4] = {};
    uint32_t written_ = 0;
    bool killed_ = false;
  };

  void DrawActive(const Shader& vertex_shader, const Shader* pixel_shader,
                  reg::RB_DEPTHCONTROL normalized_depth_control,
                  bool primitive_polygonal,
                  const PrimitiveProcessor::ProcessingResult& primitive_result,
                  uint32_t draw_scale_x, uint32_t draw_scale_y,
                  draw_util::ViewportInfo& viewport_info);
  void ResolveActive(ui::Presenter* presenter);
  bool TakeProbes(const Shader& vertex_shader,
                  const draw_util::ViewportInfo& viewport_info, float* probes);
  void ClosePass();

  VulkanCommandProcessor& command_processor_;
  const RegisterFile& register_file_;
  const Memory& memory_;
  VulkanRenderTargetCache* render_target_cache_ = nullptr;

  ShaderInterpreter interpreter_;
  PositionSink position_sink_;
  xe_upscaler_tracker* tracker_ = nullptr;

  VkDescriptorSetLayout output_set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool output_set_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet output_sets_[kMaxFramesInFlight] = {};
  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkPipeline pipeline_multisampled_ = VK_NULL_HANDLE;
  bool ready_ = false;

  bool active_ = false;
  // The pictures' size (host pixels) as of the last swap, 0 before one.
  uint32_t output_width_ = 0;
  uint32_t output_height_ = 0;
  uint32_t jitter_index_ = 0;
  // This frame's jitter in output pixels, and the output pixels a pixel of
  // the scene's render target took at the last capture.
  float jitter_x_ = 0.0f;
  float jitter_y_ = 0.0f;
  float stretch_x_ = 1.0f;
  float stretch_y_ = 1.0f;
  float next_stretch_x_ = 1.0f;
  float next_stretch_y_ = 1.0f;
  uint32_t serial_ = 0;
  bool previous_frame_valid_ = false;

  // The scene draws since the last resolve.
  uint32_t pass_draws_ = 0;
  uint32_t pass_depth_greater_ = 0;
  uint32_t pass_depth_less_ = 0;
  uint32_t pass_depth_key_ = 0;
  // The jitter they were moved by, in their render target's pixels.
  float pass_jitter_x_ = 0.0f;
  float pass_jitter_y_ = 0.0f;

  // What the frame has captured.
  bool frame_captured_ = false;
  bool frame_solved_ = false;
  bool frame_inverted_ = false;
  float frame_score_ = 0.0f;
  float frame_jitter_x_ = 0.0f;
  float frame_jitter_y_ = 0.0f;
  uint64_t frame_images_version_ = UINT64_MAX;
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_VULKAN_UPSCALER_H_
