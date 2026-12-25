/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/d3d12/d3d12_provider.h"

#include <cstdlib>

#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/string.h"
#include "xenia/ui/d3d12/d3d12_presenter.h"
#include "xenia/ui/d3d12/d3d12_util.h"
DEFINE_int32(d3d12_adapter, -1,
             "Index of the DXGI adapter to use. "
             "-1 for any physical adapter, -2 for WARP software rendering.",
             "D3D12");

namespace xe {
namespace ui {
namespace d3d12 {

bool D3D12Provider::IsD3D12APIAvailable() {
  HMODULE library_d3d12 = LoadLibraryW(L"D3D12.dll");
  if (!library_d3d12) {
    return false;
  }
  FreeLibrary(library_d3d12);
  return true;
}

#ifdef XENIA_LIBRETRO
static LUID preferred_adapter = {};
static bool preferred_adapter_set = false;
void D3D12Provider::PreferAdapter(const LUID* luid) {
  preferred_adapter_set = luid != nullptr;
  if (luid) {
    preferred_adapter = *luid;
  }
}
#endif

const std::string& D3D12Provider::GetAdapterDescription() const {
  return adapter_description_;
}

void D3D12Provider::DumpDeviceRemovedData() const {
  ID3D12DeviceRemovedExtendedData* dred;
  HRESULT hr = device_->QueryInterface(IID_PPV_ARGS(&dred));
  if (FAILED(hr)) {
    XELOGW("DRED: not available on this device (HRESULT 0x{:08X})",
           uint32_t(hr));
    return;
  }
  // Breadcrumbs and page-fault data are captured independently, so each is
  // reported on its own - a missing half is itself a finding.
  bool breadcrumbs_captured = false;
  // Breadcrumbs identify the last GPU operation that ran before the removal.
  D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT breadcrumbs;
  hr = dred->GetAutoBreadcrumbsOutput(&breadcrumbs);
  if (FAILED(hr)) {
    XELOGW("DRED: breadcrumbs unavailable (HRESULT 0x{:08X})", uint32_t(hr));
  } else {
    uint32_t node_count = 0, unfinished_count = 0;
    for (const D3D12_AUTO_BREADCRUMB_NODE* node =
             breadcrumbs.pHeadAutoBreadcrumbNode;
         node; node = node->pNext) {
      ++node_count;
      uint32_t op_count = node->BreadcrumbCount;
      uint32_t completed =
          node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0;
      if (completed >= op_count) {
        // This command list finished, so it is not where the GPU stopped.
        continue;
      }
      ++unfinished_count;
      XELOGE(
          "DRED: command list '{}' on queue '{}' stopped after {} of {} ops, "
          "next op was {}",
          node->pCommandListDebugNameA ? node->pCommandListDebugNameA
                                       : "<unnamed>",
          node->pCommandQueueDebugNameA ? node->pCommandQueueDebugNameA
                                        : "<unnamed>",
          completed, op_count, uint32_t(node->pCommandHistory[completed]));
    }
    breadcrumbs_captured = node_count != 0;
    if (!node_count) {
      XELOGW("DRED: the breadcrumb ring is empty - no command list recorded");
    } else if (!unfinished_count) {
      XELOGW(
          "DRED: all {} recorded command lists completed - the fault is not "
          "in a recorded operation",
          node_count);
    }
  }
  // Page-fault data names the allocation a bad GPU address belonged to.
  bool page_fault_captured = false;
  D3D12_DRED_PAGE_FAULT_OUTPUT page_fault;
  hr = dred->GetPageFaultAllocationOutput(&page_fault);
  if (FAILED(hr)) {
    XELOGW("DRED: page-fault data unavailable (HRESULT 0x{:08X})",
           uint32_t(hr));
  } else if (!page_fault.PageFaultVA) {
    XELOGW("DRED: the removal was not a GPU page fault");
  } else {
    page_fault_captured = true;
    XELOGE("DRED: GPU page fault at virtual address 0x{:016X}",
           uint64_t(page_fault.PageFaultVA));
    uint32_t allocation_count = 0;
    for (const D3D12_DRED_ALLOCATION_NODE* node =
             page_fault.pHeadExistingAllocationNode;
         node; node = node->pNext) {
      ++allocation_count;
      XELOGE("DRED:   live allocation '{}' (type {})",
             node->ObjectNameA ? node->ObjectNameA : "<unnamed>",
             uint32_t(node->AllocationType));
    }
    for (const D3D12_DRED_ALLOCATION_NODE* node =
             page_fault.pHeadRecentFreedAllocationNode;
         node; node = node->pNext) {
      ++allocation_count;
      XELOGE("DRED:   recently freed allocation '{}' (type {})",
             node->ObjectNameA ? node->ObjectNameA : "<unnamed>",
             uint32_t(node->AllocationType));
    }
    if (!allocation_count) {
      XELOGE(
          "DRED:   no tracked allocation - the address belongs to nothing we "
          "own");
    }
  }
  if (!breadcrumbs_captured && !page_fault_captured) {
    XELOGW("DRED: nothing captured; restart with --d3d12_dred");
  }
  dred->Release();
}

// Check for Intel Arc cards and Intel Graphics iGPUs which use
// the same architecture.
bool D3D12Provider::IsIntelArcGpu() const {
  if (adapter_vendor_id_ != GpuVendorID::kIntel) {
    return false;
  }
  return adapter_description_.starts_with("Intel(R) Arc(TM)") ||
         adapter_description_.starts_with("Intel(R) Graphics");
}

std::unique_ptr<D3D12Provider> D3D12Provider::Create() {
  std::unique_ptr<D3D12Provider> provider(new D3D12Provider);
  if (!provider->Initialize()) {
    XELOGE("Unable to initialize the Direct3D 12 graphics subsystem");
    return nullptr;
  }

  return provider;
}

D3D12Provider::~D3D12Provider() {
  if (graphics_analysis_ != nullptr) {
    graphics_analysis_->Release();
  }
  if (direct_queue_ != nullptr) {
    direct_queue_->Release();
  }
  if (device_ != nullptr) {
    device_->Release();
  }
  if (dxgi_factory_ != nullptr) {
    dxgi_factory_->Release();
  }


  if (library_d3d12_ != nullptr) {
    FreeLibrary(library_d3d12_);
  }
  if (library_dxgi_ != nullptr) {
    FreeLibrary(library_dxgi_);
  }
}

bool D3D12Provider::Initialize() {
  // Load the core libraries.
  library_dxgi_ = LoadLibraryW(L"dxgi.dll");
  library_d3d12_ = LoadLibraryW(L"D3D12.dll");
  if (!library_dxgi_ || !library_d3d12_) {
    XELOGE("Failed to load dxgi.dll or D3D12.dll");
    return false;
  }
  bool libraries_loaded = true;
  libraries_loaded &=
      (pfn_create_dxgi_factory2_ = PFNCreateDXGIFactory2(
           GetProcAddress(library_dxgi_, "CreateDXGIFactory2"))) != nullptr;
  libraries_loaded &=
      (pfn_dxgi_get_debug_interface1_ = PFNDXGIGetDebugInterface1(
           GetProcAddress(library_dxgi_, "DXGIGetDebugInterface1"))) != nullptr;
  libraries_loaded &=
      (pfn_d3d12_get_debug_interface_ = PFN_D3D12_GET_DEBUG_INTERFACE(
           GetProcAddress(library_d3d12_, "D3D12GetDebugInterface"))) !=
      nullptr;
  libraries_loaded &=
      (pfn_d3d12_create_device_ = PFN_D3D12_CREATE_DEVICE(
           GetProcAddress(library_d3d12_, "D3D12CreateDevice"))) != nullptr;
  libraries_loaded &=
      (pfn_d3d12_serialize_root_signature_ = PFN_D3D12_SERIALIZE_ROOT_SIGNATURE(
           GetProcAddress(library_d3d12_, "D3D12SerializeRootSignature"))) !=
      nullptr;
  if (!libraries_loaded) {
    XELOGE("Failed to get DXGI or Direct3D 12 functions");
    return false;
  }





  // Create the DXGI factory.
  IDXGIFactory2* dxgi_factory;
  if (FAILED(pfn_create_dxgi_factory2_(0, IID_PPV_ARGS(&dxgi_factory)))) {
    XELOGE("Failed to create a DXGI factory");
    return false;
  }

  // Choose the adapter.
  uint32_t adapter_index = 0;
  IDXGIAdapter1* adapter = nullptr;
#ifdef XENIA_LIBRETRO
  if (preferred_adapter_set && cvars::d3d12_adapter == -1) {
    while (dxgi_factory->EnumAdapters1(adapter_index, &adapter) == S_OK) {
      DXGI_ADAPTER_DESC1 adapter_desc;
      if (SUCCEEDED(adapter->GetDesc1(&adapter_desc)) &&
          adapter_desc.AdapterLuid.LowPart == preferred_adapter.LowPart &&
          adapter_desc.AdapterLuid.HighPart == preferred_adapter.HighPart &&
          SUCCEEDED(pfn_d3d12_create_device_(adapter, D3D_FEATURE_LEVEL_11_0,
                                             __uuidof(ID3D12Device),
                                             nullptr))) {
        break;
      }
      adapter->Release();
      adapter = nullptr;
      ++adapter_index;
    }
    if (adapter == nullptr) {
      adapter_index = 0;
    }
  }
#endif
  while (adapter == nullptr &&
         dxgi_factory->EnumAdapters1(adapter_index, &adapter) == S_OK) {
    DXGI_ADAPTER_DESC1 adapter_desc;
    if (SUCCEEDED(adapter->GetDesc1(&adapter_desc))) {
      if (SUCCEEDED(pfn_d3d12_create_device_(adapter, D3D_FEATURE_LEVEL_11_0,
                                             __uuidof(ID3D12Device), nullptr))) {
        if (cvars::d3d12_adapter >= 0) {
          if (adapter_index == cvars::d3d12_adapter) {
            break;
          }
        } else if (cvars::d3d12_adapter == -2) {
          if (adapter_desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            break;
          }
        } else {
          if (!(adapter_desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            break;
          }
        }
      }
    }
    adapter->Release();
    adapter = nullptr;
    ++adapter_index;
  }
  if (adapter == nullptr) {
    XELOGE(
        "Failed to get an adapter supporting Direct3D 12 with the feature "
        "level of at least 11_0");
    dxgi_factory->Release();
    return false;
  }
  DXGI_ADAPTER_DESC adapter_desc;
  if (FAILED(adapter->GetDesc(&adapter_desc))) {
    XELOGE("Failed to get the DXGI adapter description");
    adapter->Release();
    dxgi_factory->Release();
    return false;
  }
#ifdef XENIA_LIBRETRO
  adapter_luid_ = adapter_desc.AdapterLuid;
#endif
  adapter_vendor_id_ = GpuVendorID(adapter_desc.VendorId);
  adapter_device_id_ = adapter_desc.DeviceId;

  int adapter_name_mb_size = WideCharToMultiByte(
      CP_UTF8, 0, adapter_desc.Description, -1, nullptr, 0, nullptr, nullptr);
  if (adapter_name_mb_size != 0) {
    char* adapter_name_mb =
        reinterpret_cast<char*>(alloca(adapter_name_mb_size));
    if (WideCharToMultiByte(CP_UTF8, 0, adapter_desc.Description, -1,
                            adapter_name_mb, adapter_name_mb_size, nullptr,
                            nullptr) != 0) {
      adapter_description_ = adapter_name_mb;
      XELOGD3D("DXGI adapter: {} (vendor 0x{:04X}, device 0x{:04X})",
               adapter_name_mb, adapter_desc.VendorId, adapter_desc.DeviceId);
    }
  }

  // Create the Direct3D 12 device.
  ID3D12Device* device;
  if (FAILED(pfn_d3d12_create_device_(adapter, D3D_FEATURE_LEVEL_11_0,
                                      IID_PPV_ARGS(&device)))) {
    XELOGE("Failed to create a Direct3D 12 feature level 11_0 device");
    adapter->Release();
    dxgi_factory->Release();
    return false;
  }
  adapter->Release();

  // Native descriptor-heap indexing requires Shader Model 6.6 support.
  {
    D3D12_FEATURE_DATA_SHADER_MODEL shader_model;
    shader_model.HighestShaderModel = D3D_SHADER_MODEL_6_6;
    bool shader_model_6_6_supported =
        SUCCEEDED(device->CheckFeatureSupport(
            D3D12_FEATURE_SHADER_MODEL, &shader_model, sizeof(shader_model))) &&
        shader_model.HighestShaderModel >= D3D_SHADER_MODEL_6_6;
    if (!shader_model_6_6_supported) {
      device->Release();
      dxgi_factory->Release();
      XELOGE(
          "The Direct3D 12 device lacks Shader Model 6.6 required for native "
          "descriptor heaps");
      return false;
    }
  }

  // Configure the Direct3D 12 debug info queue.
  ID3D12InfoQueue* d3d12_info_queue;
  if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d3d12_info_queue)))) {
    // Increase message storage limit for debugging.
    d3d12_info_queue->SetMessageCountLimit(1024);
    D3D12_MESSAGE_SEVERITY d3d12_info_queue_denied_severities[] = {
        D3D12_MESSAGE_SEVERITY_INFO,
    };
    D3D12_MESSAGE_ID d3d12_info_queue_denied_messages[] = {
        // Xbox 360 vertex fetch is explicit in shaders.
        D3D12_MESSAGE_ID_CREATEINPUTLAYOUT_EMPTY_LAYOUT,
        // Bug in the debug layer (fixed in some version of Windows) - gaps in
        // render target bindings must be represented with a fully typed RTV
        // descriptor and DXGI_FORMAT_UNKNOWN in the pipeline state, but older
        // debug layer versions give a format mismatch error in this case.
        D3D12_MESSAGE_ID_RENDER_TARGET_FORMAT_MISMATCH_PIPELINE_STATE,
        // Render targets and shader exports don't have to match on the Xbox
        // 360.
        D3D12_MESSAGE_ID_CREATEGRAPHICSPIPELINESTATE_RENDERTARGETVIEW_NOT_SET,
        // Arbitrary scissor can be specified by the guest, also it can be
        // explicitly used to disable drawing.
        D3D12_MESSAGE_ID_DRAW_EMPTY_SCISSOR_RECTANGLE,
        // Arbitrary clear values can be specified by the guest.
        D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE,
        D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE,
    };
    D3D12_INFO_QUEUE_FILTER d3d12_info_queue_filter = {};
    d3d12_info_queue_filter.DenyList.NumSeverities =
        UINT(xe::countof(d3d12_info_queue_denied_severities));
    d3d12_info_queue_filter.DenyList.pSeverityList =
        d3d12_info_queue_denied_severities;
    d3d12_info_queue_filter.DenyList.NumIDs =
        UINT(xe::countof(d3d12_info_queue_denied_messages));
    d3d12_info_queue_filter.DenyList.pIDList = d3d12_info_queue_denied_messages;
    d3d12_info_queue->PushStorageFilter(&d3d12_info_queue_filter);
    d3d12_info_queue->Release();
  }

  // Create the command queue for graphics.
  D3D12_COMMAND_QUEUE_DESC queue_desc;
  queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  queue_desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
  queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
  queue_desc.NodeMask = 0;
  ID3D12CommandQueue* direct_queue;
  if (FAILED(device->CreateCommandQueue(&queue_desc,
                                        IID_PPV_ARGS(&direct_queue)))) {
    bool queue_created = false;
    if (queue_desc.Priority == D3D12_COMMAND_QUEUE_PRIORITY_GLOBAL_REALTIME) {
      XELOGW(
          "Failed to create a Direct3D 12 direct command queue with global "
          "realtime priority, falling back to high priority, try launching "
          "Xenia as administrator");
      queue_desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
      queue_created = SUCCEEDED(
          device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&direct_queue)));
    }
    if (!queue_created) {
      XELOGE("Failed to create a Direct3D 12 direct command queue");
      device->Release();
      dxgi_factory->Release();
      return false;
    }
  }

  dxgi_factory_ = dxgi_factory;
  device_ = device;
  direct_queue_ = direct_queue;

  // Get descriptor sizes for each type.
  for (uint32_t i = 0; i < D3D12_DESCRIPTOR_HEAP_TYPE_NUM_TYPES; ++i) {
    descriptor_sizes_[i] =
        device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE(i));
  }

  // Check if optional features are supported.
  // D3D12_HEAP_FLAG_CREATE_NOT_ZEROED requires Windows 10 2004 (indicated by
  // the availability of ID3D12Device8 or D3D12_FEATURE_D3D12_OPTIONS7).
  heap_flag_create_not_zeroed_ = D3D12_HEAP_FLAG_NONE;
  D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7;
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7,
                                            &options7, sizeof(options7)))) {
    heap_flag_create_not_zeroed_ = D3D12_HEAP_FLAG_CREATE_NOT_ZEROED;
  }
  ps_specified_stencil_reference_supported_ = false;
  rasterizer_ordered_views_supported_ = false;
  resource_binding_tier_ = D3D12_RESOURCE_BINDING_TIER_1;
  tiled_resources_tier_ = D3D12_TILED_RESOURCES_TIER_NOT_SUPPORTED;
  unaligned_block_textures_supported_ = false;
  D3D12_FEATURE_DATA_D3D12_OPTIONS options;
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS,
                                            &options, sizeof(options)))) {
    ps_specified_stencil_reference_supported_ =
        bool(options.PSSpecifiedStencilRefSupported);
    rasterizer_ordered_views_supported_ = bool(options.ROVsSupported);
    resource_binding_tier_ = options.ResourceBindingTier;
    tiled_resources_tier_ = options.TiledResourcesTier;
  }
  programmable_sample_positions_tier_ =
      D3D12_PROGRAMMABLE_SAMPLE_POSITIONS_TIER_NOT_SUPPORTED;
  D3D12_FEATURE_DATA_D3D12_OPTIONS2 options2;
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS2,
                                            &options2, sizeof(options2)))) {
    programmable_sample_positions_tier_ =
        options2.ProgrammableSamplePositionsTier;
  }
  barycentrics_supported_ = false;
  D3D12_FEATURE_DATA_D3D12_OPTIONS3 options3;
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3,
                                            &options3, sizeof(options3)))) {
    barycentrics_supported_ = bool(options3.BarycentricsSupported);
  }
  D3D12_FEATURE_DATA_D3D12_OPTIONS8 options8;
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS8,
                                            &options8, sizeof(options8)))) {
    unaligned_block_textures_supported_ =
        bool(options8.UnalignedBlockTexturesSupported);
  }
  alpha_blend_factor_supported_ = false;
  D3D12_FEATURE_DATA_D3D12_OPTIONS13 options13 = {};
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS13,
                                            &options13, sizeof(options13)))) {
    alpha_blend_factor_supported_ = bool(options13.AlphaBlendFactorSupported);
  }
  virtual_address_bits_per_resource_ = 0;
  D3D12_FEATURE_DATA_GPU_VIRTUAL_ADDRESS_SUPPORT virtual_address_support;
  if (SUCCEEDED(device->CheckFeatureSupport(
          D3D12_FEATURE_GPU_VIRTUAL_ADDRESS_SUPPORT, &virtual_address_support,
          sizeof(virtual_address_support)))) {
    virtual_address_bits_per_resource_ =
        virtual_address_support.MaxGPUVirtualAddressBitsPerResource;
  }
  // Check highest supported shader model.
  highest_shader_model_ = 0x51;  // Default to SM 5.1.
  D3D12_FEATURE_DATA_SHADER_MODEL shader_model_support;
  shader_model_support.HighestShaderModel = D3D_SHADER_MODEL_6_6;
  if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL,
                                            &shader_model_support,
                                            sizeof(shader_model_support)))) {
    highest_shader_model_ = uint16_t(shader_model_support.HighestShaderModel);
  }
  XELOGD3D(
      "Direct3D 12 device and OS features:\n"
      "* Highest shader model: {}.{}\n"
      "* Max GPU virtual address bits per resource: {}\n"
      "* Non-zeroed heap creation: {}\n"
      "* Pixel-shader-specified stencil reference: {}\n"
      "* Programmable sample positions: tier {}\n"
      "* Rasterizer-ordered views: {}\n"
      "* Scalar alpha blend factor: {}\n"
      "* Resource binding: tier {}\n"
      "* Tiled resources: tier {}\n"
      "* Unaligned block-compressed textures: {}",
      (highest_shader_model_ >> 4) & 0xF, highest_shader_model_ & 0xF,
      virtual_address_bits_per_resource_,
      (heap_flag_create_not_zeroed_ & D3D12_HEAP_FLAG_CREATE_NOT_ZEROED) ? "yes"
                                                                         : "no",
      ps_specified_stencil_reference_supported_ ? "yes" : "no",
      uint32_t(programmable_sample_positions_tier_),
      rasterizer_ordered_views_supported_ ? "yes" : "no",
      alpha_blend_factor_supported_ ? "yes" : "no",
      uint32_t(resource_binding_tier_), uint32_t(tiled_resources_tier_),
      unaligned_block_textures_supported_ ? "yes" : "no");

  // Get the graphics analysis interface, will silently fail if PIX is not
  // attached.
  pfn_dxgi_get_debug_interface1_(0, IID_PPV_ARGS(&graphics_analysis_));
  return true;
}
uint32_t D3D12Provider::CreateUploadResource(
    D3D12_HEAP_FLAGS HeapFlags, _In_ const D3D12_RESOURCE_DESC* pDesc,
    D3D12_RESOURCE_STATES InitialResourceState, REFIID riidResource,
    void** ppvResource, const D3D12_CLEAR_VALUE* pOptimizedClearValue) const {
  auto device = GetDevice();

  if (FAILED(device->CreateCommittedResource(
          &ui::d3d12::util::kHeapPropertiesUpload, HeapFlags, pDesc,
          InitialResourceState, pOptimizedClearValue, riidResource,
          ppvResource))) {
    XELOGE("Failed to create the gamma ramp upload buffer");
    return UPLOAD_RESULT_CREATE_FAILED;
  }

  return UPLOAD_RESULT_CREATE_SUCCESS;
}
std::unique_ptr<Presenter> D3D12Provider::CreatePresenter() {
  return D3D12Presenter::Create(*this);
}

}  // namespace d3d12
}  // namespace ui
}  // namespace xe
