/*
 * D3D12Presenter wrapper for libretro - isolates D3D12 headers from libretro.cpp
 */

#include "libretro_d3d12_presenter.h"

#include "xenia/ui/d3d12/d3d12_presenter.h"
#include "xenia/ui/d3d12/d3d12_struct_return.h"

bool libretro_d3d12_capture_gpu_blit(xe::ui::Presenter* presenter,
                                      libretro_d3d12_lend lend,
                                      void* lend_data,
                                      uint32_t& width_out,
                                      uint32_t& height_out) {
    if (!presenter) return false;
    auto* d3d12_presenter =
        dynamic_cast<xe::ui::d3d12::D3D12Presenter*>(presenter);
    if (!d3d12_presenter) return false;
    return d3d12_presenter->CaptureGuestOutputGPUBlit(lend, lend_data,
                                                       width_out, height_out);
}

namespace {
struct ShareCall {
    xe_d3d12_share* share;
    unsigned slot;
    ID3D12Device* producer_device;
    ID3D12CommandQueue* producer_queue;
    ID3D12Device* frontend_device;
    ID3D12CommandQueue* frontend_queue;
    D3D12_RESOURCE_STATES states[XE_D3D12_SHARE_IMAGES];
    xe_d3d12_shared_frame* frame;
    unsigned images;
};
}  // namespace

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
                                       uint32_t* height_out) {
    if (!presenter) return false;
    auto* d3d12_presenter =
        dynamic_cast<xe::ui::d3d12::D3D12Presenter*>(presenter);
    if (!d3d12_presenter) return false;
    const xe::ui::d3d12::D3D12Provider& provider = d3d12_presenter->provider();
    ShareCall call = {};
    call.share = share;
    call.slot = slot;
    call.producer_device = provider.GetDevice();
    call.producer_queue = provider.GetDirectQueue();
    call.frontend_device = frontend_device;
    call.frontend_queue = frontend_queue;
    call.states[0] = color_state;
    call.states[1] = call.states[2] = input_state;
    call.frame = frame_out;
    xe::ui::d3d12::D3D12Presenter::GuestOutputShare guest_output;
    guest_output.share = [](void* data, const xe_d3d12_share_source* sources,
                            unsigned images, uint32_t width, uint32_t height,
                            unsigned* slot_out, ID3D12Fence** written_out,
                            UINT64* written_value_out) -> bool {
        ShareCall& c = *static_cast<ShareCall*>(data);
        if (!xe_d3d12_share_frame(c.share, c.slot, c.producer_device,
                                  c.producer_queue, c.frontend_device,
                                  c.frontend_queue, sources, images, width,
                                  height, c.states, c.frame))
            return false;
        c.images = images;
        *slot_out = c.slot;
        *written_out = c.frame->written;
        *written_value_out = c.frame->written_value;
        return true;
    };
    guest_output.data = &call;
    guest_output.want_inputs = want_inputs;
    const bool shared = d3d12_presenter->ShareGuestOutput(guest_output);
    *upscaler_frame_out = guest_output.frame;
    if (!shared) return false;
    *images_out = call.images;
    *width_out = guest_output.width;
    *height_out = guest_output.height;
    return true;
}

void libretro_d3d12_prefer_adapter(ID3D12Device* frontend_device) {
    if (!frontend_device) {
        xe::ui::d3d12::D3D12Provider::PreferAdapter(nullptr);
        return;
    }
    const LUID luid = xe_d3d12_adapter_luid(frontend_device);
    xe::ui::d3d12::D3D12Provider::PreferAdapter(&luid);
}
