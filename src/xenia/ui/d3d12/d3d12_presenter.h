/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_D3D12_D3D12_PRESENTER_H_
#define XENIA_UI_D3D12_D3D12_PRESENTER_H_

#include <array>
#include <cstdint>
#include <memory>
#include <utility>

#include "xenia/base/math.h"
#include "xenia/ui/d3d12/d3d12_gpu_completion_timeline.h"
#include "xenia/ui/d3d12/d3d12_provider.h"
#include "xenia/ui/presenter.h"
#ifdef XENIA_LIBRETRO
#include "libretro/core_d3d12_share.h"
#include "libretro/core_readback_ring.h"
#include "libretro/core_upscaler.h"
#endif

namespace xe {
namespace ui {
namespace d3d12 {

class D3D12Presenter final : public Presenter {
 public:
  static constexpr DXGI_FORMAT kGuestOutputFormat =
      DXGI_FORMAT_R10G10B10A2_UNORM;
  static constexpr D3D12_RESOURCE_STATES kGuestOutputInternalState =
      D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

  // The callback must use the main direct queue of the provider.
  class D3D12GuestOutputRefreshContext final
      : public GuestOutputRefreshContext {
   public:
    D3D12GuestOutputRefreshContext(bool& is_8bpc_out_ref,
                                   ID3D12Resource* resource,
                                   uint64_t upscaler_images_version = 0)
        : GuestOutputRefreshContext(is_8bpc_out_ref),
          resource_(resource),
          upscaler_images_version_(upscaler_images_version) {}

    // kGuestOutputFormat, supports UAV. The initial state in the callback is
    // kGuestOutputInternalState, and the callback must also transition it back
    // to kGuestOutputInternalState before finishing.
    ID3D12Resource* resource_uav_capable() const { return resource_.Get(); }
    // Of the upscaler's two images beside this picture, 0 when it has none.
    uint64_t upscaler_images_version() const {
      return upscaler_images_version_;
    }

   private:
    Microsoft::WRL::ComPtr<ID3D12Resource> resource_;
    uint64_t upscaler_images_version_;
  };

  static std::unique_ptr<D3D12Presenter> Create(
      const D3D12Provider& provider) {
    auto presenter = std::unique_ptr<D3D12Presenter>(
        new D3D12Presenter(provider));
    if (!presenter->InitializeSurfaceIndependent()) {
      return nullptr;
    }
    return presenter;
  }

  ~D3D12Presenter();

  const D3D12Provider& provider() const { return provider_; }


  bool CaptureGuestOutput(RawImage& image_out) override;

#ifdef XENIA_LIBRETRO
  // GPU blit capture: R10G10B10A2 readback with persistent resources,
  // converted to 8bpc into memory lent for it. Never waits for the GPU: the
  // picture lent to is the newest whose copy is done, a call or so old, and
  // false is none since the last (width and height are set all the same).
  // @width by @height RGBA8 to be written: where, and the bytes between
  // rows; nullptr for nowhere.
  typedef void* (*GuestOutputLend)(void* data, uint32_t width,
                                   uint32_t height, size_t* pitch);
  // Width and height are set whenever there was a picture, lent to or not.
  bool CaptureGuestOutputGPUBlit(GuestOutputLend lend, void* lend_data,
                                 uint32_t& width_out, uint32_t& height_out);

  // The frontend's temporal upscaler (libretro/core_upscaler.h): a guest
  // output picture's motion vectors and depth, both of the picture's size,
  // in D3D12_RESOURCE_STATE_UNORDERED_ACCESS between uses.
  static constexpr DXGI_FORMAT kUpscalerMotionFormat =
      DXGI_FORMAT_R16G16_FLOAT;
  static constexpr DXGI_FORMAT kUpscalerDepthFormat = DXGI_FORMAT_R32_FLOAT;
  struct GuestOutputUpscalerImages {
    ID3D12Resource* motion = nullptr;
    ID3D12Resource* depth = nullptr;
    // Another when they are other images.
    uint64_t version = 0;
  };
  // Refresher thread: the two images of the picture the next refresh
  // writes, made at this size if they are not there.
  bool AcquireWritableGuestOutputUpscalerImages(
      uint32_t width, uint32_t height, GuestOutputUpscalerImages& images_out);
  // Refresher thread, in a refresh: what its picture is handed over with.
  void SetWritableGuestOutputUpscalerFrame(const xe_upscaler_frame& frame) {
    guest_output_upscaler_frames_[guest_output_mailbox_writable()] = frame;
  }

  // The latest picture given to textures of another device
  // (libretro/core_d3d12_share.h): @share is called with what to copy -
  // the picture, then its motion vectors and depth when @want_inputs and
  // it has them - and answers with the slot it used and the fence that
  // says the copy is done. Nothing is awaited.
  struct GuestOutputShare {
    bool (*share)(void* data, const xe_d3d12_share_source* sources,
                  unsigned images, uint32_t width, uint32_t height,
                  unsigned* slot_out, ID3D12Fence** written_out,
                  UINT64* written_value_out) = nullptr;
    void* data = nullptr;
    bool want_inputs = false;
    // Out: FRAME_VALID only when the motion vectors and depth went along.
    xe_upscaler_frame frame = {};
    uint32_t width = 0;
    uint32_t height = 0;
  };
  bool ShareGuestOutput(GuestOutputShare& share);
#endif

  bool RefreshGuestOutputImpl(
      uint32_t mailbox_index, uint32_t frontbuffer_width,
      uint32_t frontbuffer_height,
      GuestOutputRefresher refresher, void* refresher_data,
      bool& is_8bpc_out) override;


 private:
  explicit D3D12Presenter(const D3D12Provider& provider)
      : Presenter(), provider_(provider) {}


  bool InitializeSurfaceIndependent();

  const D3D12Provider& provider_;

#ifdef XENIA_LIBRETRO
  struct GPUBlitResources {
    // A picture's copy to host memory, and what it reads, kept until the
    // slot's next copy.
    struct Slot {
      Microsoft::WRL::ComPtr<ID3D12CommandAllocator> command_allocator;
      Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> command_list;
      Microsoft::WRL::ComPtr<ID3D12Resource> readback_buffer;
      Microsoft::WRL::ComPtr<ID3D12Resource> source;
    };
    Slot slots[XE_READBACK_RING_SLOTS];
    // Which slot is copied into and which is shown; numbered by the fence.
    xe_readback_ring ring = {};
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    UINT64 fence_value = 0;
    UINT64 readback_size = 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT readback_layout = {};
    uint32_t width = 0;
    uint32_t height = 0;
  };
  GPUBlitResources gpu_blit_;
  void DestroyGPUBlitResources();
  bool CreateGPUBlitResources(uint32_t w, uint32_t h,
                              const D3D12_RESOURCE_DESC& texture_desc);
#endif

  // The first is the refresher completion timeline submission index at which
  // the guest output texture was last refreshed, the second is the reference to
  // the texture, which may be null. The indices are the mailbox indices.
  std::array<std::pair<uint64_t, Microsoft::WRL::ComPtr<ID3D12Resource>>,
             kGuestOutputMailboxSize>
      guest_output_resources_;
#ifdef XENIA_LIBRETRO
  struct GuestOutputUpscaler {
    Microsoft::WRL::ComPtr<ID3D12Resource> motion;
    Microsoft::WRL::ComPtr<ID3D12Resource> depth;
    uint64_t version = 0;
    uint32_t width = 0;
    uint32_t height = 0;
  };
  std::array<GuestOutputUpscaler, kGuestOutputMailboxSize>
      guest_output_upscalers_;
  std::array<xe_upscaler_frame, kGuestOutputMailboxSize>
      guest_output_upscaler_frames_ = {};
  uint64_t guest_output_upscaler_next_version_ = 1;
  // What a share slot's copy reads, kept until the copy is done.
  struct GuestOutputShareHold {
    Microsoft::WRL::ComPtr<ID3D12Resource> sources[XE_D3D12_SHARE_IMAGES];
    Microsoft::WRL::ComPtr<ID3D12Fence> written;
    UINT64 written_value = 0;
  };
  std::array<GuestOutputShareHold, XE_D3D12_SHARE_SLOTS>
      guest_output_share_holds_;
#endif

  // Guest refresh submissions finish before resources are destroyed.
  std::unique_ptr<D3D12GPUCompletionTimeline>
      guest_output_resource_refresher_completion_timeline_;

};

}  // namespace d3d12
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_D3D12_D3D12_PRESENTER_H_
