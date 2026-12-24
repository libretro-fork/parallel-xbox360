#include "xenia/gpu/d3d12/d3d12_upscaler.h"

#include "xenia/base/logging.h"
#include "xenia/gpu/d3d12/d3d12_command_processor.h"
#include "xenia/gpu/dxil/upscaler_capture.h"
#include "xenia/ui/d3d12/d3d12_util.h"

namespace xe {
namespace gpu {
namespace d3d12 {

static_assert(sizeof(xe_upscaler_capture) == 128,
              "The capture shader's constants are 128 bytes");

D3D12Upscaler::D3D12Upscaler(D3D12CommandProcessor& command_processor,
                             const RegisterFile& register_file,
                             const Memory& memory)
    : UpscalerScene(register_file, memory, true),
      command_processor_(command_processor) {}

D3D12Upscaler::~D3D12Upscaler() { Shutdown(); }

bool D3D12Upscaler::Initialize(D3D12RenderTargetCache& render_target_cache) {
  Shutdown();
  const ui::d3d12::D3D12Provider& provider =
      command_processor_.GetD3D12Provider();
  ID3D12Device* const device = provider.GetDevice();
  // The motion vectors and the depth are written through typed views.
  for (DXGI_FORMAT format :
       {ui::d3d12::D3D12Presenter::kUpscalerMotionFormat,
        ui::d3d12::D3D12Presenter::kUpscalerDepthFormat}) {
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
    support.Format = format;
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,
                                           &support, sizeof(support))) ||
        !(support.Support1 &
          D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW)) {
      return false;
    }
  }
  if (!InitializeScene(render_target_cache)) {
    return false;
  }
  d3d12_render_target_cache_ = &render_target_cache;

  // b0: xe_upscaler_capture. t0: the depth. u0, u1: what is written. Each
  // view its own table: the descriptors of a pass are not next to each
  // other.
  D3D12_DESCRIPTOR_RANGE ranges[3] = {};
  ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
  ranges[0].NumDescriptors = 1;
  ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
  ranges[1].NumDescriptors = 1;
  ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
  ranges[2].NumDescriptors = 1;
  ranges[2].BaseShaderRegister = 1;
  D3D12_ROOT_PARAMETER parameters[kRootParameterCount] = {};
  parameters[kRootParameterConstants].ParameterType =
      D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  parameters[kRootParameterConstants].Constants.Num32BitValues =
      sizeof(xe_upscaler_capture) / sizeof(uint32_t);
  for (UINT i = 0; i < 3; ++i) {
    D3D12_ROOT_PARAMETER& parameter = parameters[kRootParameterSource + i];
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable.NumDescriptorRanges = 1;
    parameter.DescriptorTable.pDescriptorRanges = &ranges[i];
  }
  D3D12_ROOT_SIGNATURE_DESC root_signature_desc = {};
  root_signature_desc.NumParameters = kRootParameterCount;
  root_signature_desc.pParameters = parameters;
  *(root_signature_.ReleaseAndGetAddressOf()) =
      ui::d3d12::util::CreateRootSignature(provider, root_signature_desc);
  if (!root_signature_) {
    XELOGE("D3D12Upscaler: failed to create the capture root signature");
    Shutdown();
    return false;
  }
  for (int multisampled = 0; multisampled < 2; ++multisampled) {
    XeDxilShaderBinary binary = {};
    Microsoft::WRL::ComPtr<ID3D12PipelineState>& pipeline =
        multisampled ? pipeline_multisampled_ : pipeline_;
    if (xe_dxil_build_upscaler_capture(multisampled, &binary)) {
      *(pipeline.ReleaseAndGetAddressOf()) =
          ui::d3d12::util::CreateComputePipeline(
              device, binary.data, binary.size, root_signature_.Get());
    }
    xe_dxil_shader_binary_free(&binary);
    if (!pipeline) {
      XELOGE("D3D12Upscaler: failed to create the capture pipelines");
      Shutdown();
      return false;
    }
  }
  SetReady(true);
  return true;
}

void D3D12Upscaler::Shutdown() {
  pipeline_multisampled_.Reset();
  pipeline_.Reset();
  root_signature_.Reset();
  d3d12_render_target_cache_ = nullptr;
  ShutdownScene();
}

bool D3D12Upscaler::AcquireCapture(ui::Presenter* presenter,
                                   uint32_t depth_key, uint32_t width,
                                   uint32_t height,
                                   CaptureSource& source_out) {
  if (!presenter ||
      !static_cast<ui::d3d12::D3D12Presenter*>(presenter)
           ->AcquireWritableGuestOutputUpscalerImages(width, height,
                                                      capture_images_)) {
    return false;
  }
  if (!d3d12_render_target_cache_->UseDepthAsUpscalerSource(
          depth_key, capture_source_srv_, source_out.width, source_out.height,
          source_out.scale_x, source_out.scale_y, source_out.multisampled)) {
    return false;
  }
  source_out.images_version = capture_images_.version;
  return true;
}

bool D3D12Upscaler::RunCapture(const CaptureSource& source,
                               const xe_upscaler_capture* capture,
                               bool first_write, uint32_t dispatch_width,
                               uint32_t dispatch_height) {
  // (the images rest in UNORDERED_ACCESS: there is nothing to do for a
  // frame's first write of them)
  (void)first_write;
  ui::d3d12::util::DescriptorCpuGpuHandlePair descriptors[3];
  if (!capture ||
      !command_processor_.RequestOneUseSingleViewDescriptors(3, descriptors)) {
    command_processor_.SubmitBarriers();
    return false;
  }
  ID3D12Device* const device =
      command_processor_.GetD3D12Provider().GetDevice();
  device->CopyDescriptorsSimple(1, descriptors[0].first, capture_source_srv_,
                                D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc = {};
  uav_desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
  uav_desc.Format = ui::d3d12::D3D12Presenter::kUpscalerMotionFormat;
  device->CreateUnorderedAccessView(capture_images_.motion, nullptr, &uav_desc,
                                    descriptors[1].first);
  uav_desc.Format = ui::d3d12::D3D12Presenter::kUpscalerDepthFormat;
  device->CreateUnorderedAccessView(capture_images_.depth, nullptr, &uav_desc,
                                    descriptors[2].first);
  // Passes of one frame write the same images one after another.
  command_processor_.PushUAVBarrier(capture_images_.motion);
  command_processor_.PushUAVBarrier(capture_images_.depth);
  command_processor_.SubmitBarriers();

  DeferredCommandList& command_list =
      command_processor_.GetDeferredCommandList();
  command_list.D3DSetComputeRootSignature(root_signature_.Get());
  command_list.D3DSetComputeRoot32BitConstants(
      kRootParameterConstants, sizeof(*capture) / sizeof(uint32_t), capture,
      0);
  for (UINT i = 0; i < 3; ++i) {
    command_list.D3DSetComputeRootDescriptorTable(kRootParameterSource + i,
                                                  descriptors[i].second);
  }
  command_processor_.SetExternalPipeline(
      source.multisampled ? pipeline_multisampled_.Get() : pipeline_.Get());
  command_list.D3DDispatch((dispatch_width + 7) / 8, (dispatch_height + 7) / 8,
                           1);
  return true;
}

void D3D12Upscaler::OnSwap(ui::d3d12::D3D12Presenter& presenter,
                           uint64_t images_version, uint32_t width,
                           uint32_t height) {
  presenter.SetWritableGuestOutputUpscalerFrame(
      NextFrame(images_version, width, height));
}

}  // namespace d3d12
}  // namespace gpu
}  // namespace xe
