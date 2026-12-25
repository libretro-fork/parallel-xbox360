/* Frontend D3D12 frame ownership and v1/v2 handoff; MSVC C89. */
#ifndef PARALLEL_XBOX360_D3D12_VIDEO_H
#define PARALLEL_XBOX360_D3D12_VIDEO_H
#include "libretro.h"
#include "core_d3d12_fence.h"
#include "libretro_d3d12.h"
#ifdef __cplusplus
extern "C" {
#endif
#define XE_D3D12_VIDEO_SLOTS 32
#define XE_D3D12_VIDEO_TIMEOUT_MS 5000
struct xe_d3d12_video_frame {
  ID3D12Device *device;
  ID3D12Resource *texture, *upload;
  void *mapped;
  ID3D12CommandAllocator *allocator;
  ID3D12GraphicsCommandList *commands;
  ID3D12Fence *fence;
  HANDLE event;
  UINT64 value;
  unsigned width, height;
  D3D12_RESOURCE_STATES state;
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout;
};
typedef struct xe_d3d12_video {
  const struct retro_hw_render_interface_d3d12 *frontend;
  struct xe_d3d12_video_frame frames[XE_D3D12_VIDEO_SLOTS];
  struct xe_d3d12_video_frame *lent; /* between lend and commit */
  unsigned legacy_slot, generation;
  int fenced;
  HRESULT last_error;
} xe_d3d12_video;
void xe_d3d12_video_negotiate(retro_environment_t environment);
int xe_d3d12_video_bind(xe_d3d12_video *video,
    const struct retro_hw_render_interface_d3d12 *frontend);
/* Detach borrowed callbacks first, then retire frames within a shared budget.
 * A stalled GPU retains its slot's COM references/event rather than freeing
 * resources without completion proof. It can be retried while the core lives. */
int xe_d3d12_video_detach(xe_d3d12_video *video, unsigned timeout_ms);
/* On success exactly one refresh is called. Failure calls none; the caller
 * supplies its ordinary duplicate frame so retro_run still presents once. */
int xe_d3d12_video_present(xe_d3d12_video *video, const void *pixels,
    unsigned width, unsigned height, retro_video_refresh_t refresh);
/* The same in two steps, for a picture written straight into the frame's
 * upload memory rather than copied into it. Lend gives @height rows of
 * @width RGBA8 pixels, *@pitch bytes apart, write-only (read it back and it
 * is slow); NULL when there is no frame to be had, which includes the GPU
 * not being done with this one's last picture: nothing here waits for it,
 * and the caller shows no new picture instead. Commit hands that frame
 * over as present does, and is the only thing to call after a lend. */
void *xe_d3d12_video_lend(xe_d3d12_video *video, unsigned width, unsigned height,
    size_t *pitch);
int xe_d3d12_video_commit(xe_d3d12_video *video, retro_video_refresh_t refresh);
/* A black picture, handed over like any other: for a frontend that has to
 * be shown something before it answers. A duplicate frame (NULL) is not
 * that to RetroArch's driver, which finds out the size on screen that its
 * temporal upscaler renders for from the first frame of the core's own. */
int xe_d3d12_video_blank(xe_d3d12_video *video, unsigned width, unsigned height,
    retro_video_refresh_t refresh);
/* For a frame the core has in a texture of the frontend's device already
 * (core_d3d12_share.h). The slot it belongs to, once the frontend is done
 * with what it had there last; -1 when there is none. */
int xe_d3d12_video_slot(xe_d3d12_video *video);
/* Hands that texture over and calls refresh once: complete, and in
 * required_state, when @fence reaches @value. True when the frontend copied
 * it before returning (version 1) and the binding is still the same: the
 * caller's next use of the slot is to follow that copy. */
int xe_d3d12_video_hand_over(xe_d3d12_video *video, ID3D12Resource *texture,
    DXGI_FORMAT format, ID3D12Fence *fence, UINT64 value,
    unsigned width, unsigned height, retro_video_refresh_t refresh);
#ifdef __cplusplus
}
#endif
#endif
