// The frontend's temporal upscaler on Direct3D 12: the capture pass of
// gpu/upscaler_scene.h. The two capture pipelines, native DXIL of
// gpu/dxil/upscaler_capture.h, are made at initialization; nothing is
// compiled or allocated while a title draws.

#ifndef XENIA_GPU_D3D12_D3D12_UPSCALER_H_
#define XENIA_GPU_D3D12_D3D12_UPSCALER_H_

#include <cstdint>

#include "xenia/gpu/d3d12/d3d12_render_target_cache.h"
#include "xenia/gpu/upscaler_scene.h"
#include "xenia/ui/d3d12/d3d12_presenter.h"

namespace xe {
namespace gpu {
namespace d3d12 {

class D3D12CommandProcessor;

class D3D12Upscaler final : public UpscalerScene {
 public:
  D3D12Upscaler(D3D12CommandProcessor& command_processor,
                const RegisterFile& register_file, const Memory& memory);
  ~D3D12Upscaler() override;

  // False leaves the upscaler off for this device or render target path;
  // nothing else fails with it.
  bool Initialize(D3D12RenderTargetCache& render_target_cache);
  void Shutdown();

  // In a guest output refresh of @width x @height beside the images of
  // @images_version: what the picture is handed over with, and the next
  // frame begins.
  void OnSwap(ui::d3d12::D3D12Presenter& presenter, uint64_t images_version,
              uint32_t width, uint32_t height);

 protected:
  bool AcquireCapture(ui::Presenter* presenter, uint32_t depth_key,
                      uint32_t width, uint32_t height,
                      CaptureSource& source_out) override;
  bool RunCapture(const CaptureSource& source,
                  const xe_upscaler_capture* capture, bool first_write,
                  uint32_t dispatch_width, uint32_t dispatch_height) override;

 private:
  enum RootParameter : UINT {
    kRootParameterConstants,
    kRootParameterSource,
    kRootParameterMotion,
    kRootParameterDepth,
    kRootParameterCount,
  };

  D3D12CommandProcessor& command_processor_;
  D3D12RenderTargetCache* d3d12_render_target_cache_ = nullptr;

  Microsoft::WRL::ComPtr<ID3D12RootSignature> root_signature_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline_;
  Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline_multisampled_;

  // Of the capture acquired last.
  ui::d3d12::D3D12Presenter::GuestOutputUpscalerImages capture_images_ = {};
  D3D12_CPU_DESCRIPTOR_HANDLE capture_source_srv_ = {};
};

}  // namespace d3d12
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_D3D12_D3D12_UPSCALER_H_
