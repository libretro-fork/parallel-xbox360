/* Frames given to the frontend's D3D12 queue from the core's own without
 * passing through the CPU: textures and fences both sides have, and the
 * two queues ordered by them. A process has one device for an adapter, so
 * where the core and the frontend are on the same adapter - the case that
 * works - the two "devices" are one and only the queues differ; devices of
 * two adapters share nothing and are refused. Nothing here waits on the
 * CPU while frames flow. MSVC C89. */
#ifndef PARALLEL_XBOX360_D3D12_SHARE_H
#define PARALLEL_XBOX360_D3D12_SHARE_H
#include "core_d3d12_fence.h"
#ifdef __cplusplus
extern "C" {
#endif
#define XE_D3D12_SHARE_SLOTS 32
#define XE_D3D12_SHARE_IMAGES 3 /* the picture, its motion vectors, its depth */
#define XE_D3D12_SHARE_TIMEOUT_MS 5000
struct xe_d3d12_share_slot {
  ID3D12Device *producer_device, *consumer_device;
  /* The same textures on the core's device and on the frontend's. */
  ID3D12Resource *produced[XE_D3D12_SHARE_IMAGES];
  ID3D12Resource *consumed[XE_D3D12_SHARE_IMAGES];
  /* written: the core's queue has filled them. returned: the frontend's has
   * put them back in COMMON. Each is signalled on one device and waited
   * for by the other's queue. frame: the frontend's device has them in the
   * states they are handed over in. */
  ID3D12Fence *written, *written_consumer, *returned, *returned_producer, *frame;
  ID3D12CommandAllocator *producer_allocator, *consumer_allocator;
  ID3D12GraphicsCommandList *producer_list, *consumer_list;
  HANDLE event;
  UINT64 written_value, returned_value, frame_value;
  DXGI_FORMAT formats[XE_D3D12_SHARE_IMAGES];
  D3D12_RESOURCE_STATES states[XE_D3D12_SHARE_IMAGES];
  unsigned width, height, images;
  int handed; /* the frontend's device has them in states[] */
};
typedef struct xe_d3d12_share {
  struct xe_d3d12_share_slot slots[XE_D3D12_SHARE_SLOTS];
  HRESULT last_error;
  int unsupported; /* the two devices do not share: nothing more is tried */
} xe_d3d12_share;
/* What a frame is copied from, on the core's device: a texture of the
 * frame's size, in @state before and after. */
struct xe_d3d12_share_source {
  ID3D12Resource *resource;
  DXGI_FORMAT format;
  D3D12_RESOURCE_STATES state;
};
struct xe_d3d12_shared_frame {
  ID3D12Resource *textures[XE_D3D12_SHARE_IMAGES]; /* the frontend's device */
  ID3D12Fence *fence; /* the frontend's device: complete, and in their states */
  UINT64 value;
  ID3D12Fence *written; /* the core's device: the sources are read */
  UINT64 written_value;
};
/* Copies @images sources into the slot's textures and leaves those, on the
 * frontend's device, in @states once frame->fence reaches frame->value.
 * The frontend must be done with what the slot handed over last; while the
 * GPU is not, the call fails without waiting. On failure nothing is handed
 * over and the caller shows its last frame again, or, once @share says
 * unsupported, presents some other way. */
int xe_d3d12_share_frame(xe_d3d12_share *share, unsigned slot,
    ID3D12Device *producer_device, ID3D12CommandQueue *producer_queue,
    ID3D12Device *consumer_device, ID3D12CommandQueue *consumer_queue,
    const struct xe_d3d12_share_source *sources, unsigned images,
    unsigned width, unsigned height, const D3D12_RESOURCE_STATES *states,
    struct xe_d3d12_shared_frame *frame);
/* A frontend that copied the textures inside video_refresh (interface
 * version 1): the slot's next use follows that copy. */
void xe_d3d12_share_consumed(xe_d3d12_share *share, unsigned slot,
    ID3D12CommandQueue *consumer_queue);
/* Frees every slot within a shared budget. A slot whose GPU work has not
 * finished keeps its references; false then, and it can be tried again. */
int xe_d3d12_share_release(xe_d3d12_share *share, unsigned timeout_ms);
#ifdef __cplusplus
}
#endif
#endif
