/*
 * Thin wrapper around D3D12Presenter for the libretro core.
 * Isolates the D3D12 presenter header dependency from libretro.cpp.
 */
#ifndef LIBRETRO_D3D12_PRESENTER_H
#define LIBRETRO_D3D12_PRESENTER_H

#include <cstdint>

#include "core_d3d12_share.h"
#include "core_upscaler.h"

// Forward declare
namespace xe {
namespace ui { class Presenter; }
}

// GPU blit capture: R10G10B10A2 readback + 10bpc???8bpc via D3D12Presenter.
bool libretro_d3d12_capture_gpu_blit(xe::ui::Presenter* presenter,
                                      const void*& data_out,
                                      uint32_t& width_out,
                                      uint32_t& height_out);

// The latest guest output, with its motion vectors and depth when
// @want_inputs and it has them, into the textures @slot of @share has on
// the frontend's device, GPU to GPU (core_d3d12_share.h). @images_out: 1
// for the picture alone, XE_D3D12_SHARE_IMAGES with the upscaler's inputs
// (XE_UPSCALER_FRAME_VALID in @upscaler_frame_out then).
bool libretro_d3d12_share_guest_output(xe::ui::Presenter* presenter,
                                       xe_d3d12_share* share, unsigned slot,
                                       ID3D12Device* frontend_device,
                                       ID3D12CommandQueue* frontend_queue,
                                       D3D12_RESOURCE_STATES color_state,
                                       D3D12_RESOURCE_STATES input_state,
                                       bool want_inputs,
                                       xe_d3d12_shared_frame* frame_out,
                                       unsigned* images_out,
                                       xe_upscaler_frame* upscaler_frame_out,
                                       uint32_t* width_out,
                                       uint32_t* height_out);

// The adapter Xenia's device is made on next: that of the frontend's
// device, which the two must have in common to share textures. Null
// leaves the choice to Xenia.
void libretro_d3d12_prefer_adapter(ID3D12Device* frontend_device);

#endif // LIBRETRO_D3D12_PRESENTER_H
