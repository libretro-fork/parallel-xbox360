// The frontend's temporal upscaler (libretro/core_upscaler.h), the part
// every graphics API shares: scene draws are jittered and a few of their
// vertices followed from frame to frame, and when the scene is resolved
// the backend writes its depth and the motion read off it beside the
// picture the frontend is given.
//
// Host render targets only. Nothing is compiled or allocated while a title
// draws.

#ifndef XENIA_GPU_UPSCALER_SCENE_H_
#define XENIA_GPU_UPSCALER_SCENE_H_

#include <cstdint>

#include "libretro/core_upscaler.h"
#include "xenia/gpu/draw_util.h"
#include "xenia/gpu/primitive_processor.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/render_target_cache.h"
#include "xenia/gpu/shader.h"
#include "xenia/gpu/shader_interpreter.h"
#include "xenia/memory.h"
#include "xenia/ui/presenter.h"

namespace xe {
namespace gpu {

class UpscalerScene {
 public:
  virtual ~UpscalerScene();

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

 protected:
  // What a capture reads and writes: the version of the picture's two
  // images (another when they are other images), and the depth render
  // target's size in host pixels and the scale it is drawn at.
  struct CaptureSource {
    uint64_t images_version = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t scale_x = 1;
    uint32_t scale_y = 1;
    bool multisampled = false;
  };

  // @ndc_y_up: as the backend asks GetHostViewportInfo for it
  // (origin_bottom_left).
  UpscalerScene(const RegisterFile& register_file, const Memory& memory,
                bool ndc_y_up);

  // False leaves the upscaler off for this render target path.
  bool InitializeScene(RenderTargetCache& render_target_cache);
  void ShutdownScene();
  // The backend's pipelines are there.
  void SetReady(bool ready) { ready_ = ready; }
  RenderTargetCache* render_target_cache() const {
    return render_target_cache_;
  }

  // The writable picture's two images of @width x @height, and the depth
  // render target of @depth_key made readable by the pass. False when
  // either is not to be had: nothing is captured.
  virtual bool AcquireCapture(ui::Presenter* presenter, uint32_t depth_key,
                              uint32_t width, uint32_t height,
                              CaptureSource& source_out) = 0;
  // After a true AcquireCapture. @first_write: nothing of this frame is in
  // the images yet, whatever read them last is done with them. A null
  // @capture runs no pass (the images are still left as a pass would).
  // False: nothing was written.
  virtual bool RunCapture(const CaptureSource& source,
                          const xe_upscaler_capture* capture, bool first_write,
                          uint32_t dispatch_width,
                          uint32_t dispatch_height) = 0;

  // In a guest output refresh of @width x @height into the images of
  // @image_version: what the picture is handed over with, and the next
  // frame begins.
  xe_upscaler_frame NextFrame(uint64_t image_version, uint32_t width,
                              uint32_t height);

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
                  const xe_upscaler_viewport& viewport, float* probes);
  void ClosePass();

  const RegisterFile& register_file_;
  const Memory& memory_;
  const bool ndc_y_up_;
  RenderTargetCache* render_target_cache_ = nullptr;

  ShaderInterpreter interpreter_;
  PositionSink position_sink_;
  xe_upscaler_tracker* tracker_ = nullptr;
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
  uint32_t history_ = 0;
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
  // (kept from one frame to the next: a pass that tests for equality only
  // does not say)
  bool frame_inverted_ = false;
  float frame_score_ = 0.0f;
  // The last pass captured, and the frame's camera.
  uint32_t frame_draws_ = 0;
  int32_t frame_rect_[6] = {};
  xe_upscaler_camera camera_ = {};
  float frame_jitter_x_ = 0.0f;
  float frame_jitter_y_ = 0.0f;
  uint64_t frame_images_version_ = UINT64_MAX;
};

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_UPSCALER_SCENE_H_
