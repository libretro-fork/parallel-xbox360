#define COBJMACROS
#include "core_d3d12_share.h"
#include <unknwn.h>
#include <string.h>

#define RELEASE(type, pointer) do { if (pointer) { type##_Release(pointer); pointer = NULL; } } while (0)

static int idle(struct xe_d3d12_share_slot *slot, unsigned timeout_ms) {
  /* frame follows written and returned on the frontend's queue. */
  return xe_d3d12_wait_fence(slot->frame, slot->frame_value, slot->event, timeout_ms) > 0 &&
      xe_d3d12_wait_fence(slot->written, slot->written_value, slot->event, timeout_ms) > 0 &&
      xe_d3d12_wait_fence(slot->returned, slot->returned_value, slot->event, timeout_ms) > 0;
}

static int release_slot(struct xe_d3d12_share_slot *slot, unsigned timeout_ms) {
  unsigned i;
  if (!idle(slot, timeout_ms)) return 0;
  RELEASE(ID3D12GraphicsCommandList, slot->producer_list);
  RELEASE(ID3D12GraphicsCommandList, slot->consumer_list);
  RELEASE(ID3D12CommandAllocator, slot->producer_allocator);
  RELEASE(ID3D12CommandAllocator, slot->consumer_allocator);
  RELEASE(ID3D12Fence, slot->frame);
  RELEASE(ID3D12Fence, slot->returned_producer);
  RELEASE(ID3D12Fence, slot->returned);
  RELEASE(ID3D12Fence, slot->written_consumer);
  RELEASE(ID3D12Fence, slot->written);
  for (i = 0; i < XE_D3D12_SHARE_IMAGES; ++i) {
    RELEASE(ID3D12Resource, slot->consumed[i]);
    RELEASE(ID3D12Resource, slot->produced[i]);
  }
  if (slot->event) CloseHandle(slot->event);
  memset(slot, 0, sizeof(*slot));
  return 1;
}

int xe_d3d12_share_release(xe_d3d12_share *share, unsigned timeout_ms) {
  ULONGLONG start = GetTickCount64(), elapsed;
  unsigned i;
  int complete = 1;
  for (i = 0; i < XE_D3D12_SHARE_SLOTS; ++i) {
    elapsed = GetTickCount64() - start;
    if (!release_slot(&share->slots[i],
          elapsed >= timeout_ms ? 0 : timeout_ms - (unsigned)elapsed))
      complete = 0;
  }
  if (complete) share->unsupported = 0;
  return complete;
}

/* An object of @from opened on @to. One adapter has one device in a
 * process, so the usual case is the same device, and its own object. */
static HRESULT open_on(ID3D12Device *from, ID3D12Device *to, IUnknown *object,
    REFIID iid, void **opened) {
  HANDLE handle = NULL;
  HRESULT hr;
  if (from == to) {
    IUnknown_AddRef(object);
    *opened = object;
    return S_OK;
  }
  hr = ID3D12Device_CreateSharedHandle(from, (ID3D12DeviceChild *)object,
      NULL, GENERIC_ALL, NULL, &handle);
  if (FAILED(hr)) return hr;
  hr = ID3D12Device_OpenSharedHandle(to, handle, iid, opened);
  CloseHandle(handle);
  return hr;
}

static HRESULT make_list(ID3D12Device *device, ID3D12CommandAllocator **allocator,
    ID3D12GraphicsCommandList **list) {
  HRESULT hr = ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT,
      &IID_ID3D12CommandAllocator, (void **)allocator);
  if (FAILED(hr)) return hr;
  hr = ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
      *allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)list);
  if (FAILED(hr)) return hr;
  return ID3D12GraphicsCommandList_Close(*list);
}

static HRESULT create_slot(struct xe_d3d12_share_slot *slot,
    ID3D12Device *producer, ID3D12Device *consumer,
    const struct xe_d3d12_share_source *sources, unsigned images,
    unsigned width, unsigned height) {
  D3D12_RESOURCE_DESC desc;
  D3D12_HEAP_PROPERTIES heap;
  HRESULT hr;
  unsigned i;
  const int two = producer != consumer;
  slot->producer_device = producer;
  slot->consumer_device = consumer;
  memset(&heap, 0, sizeof(heap)); heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  memset(&desc, 0, sizeof(desc));
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width = width; desc.Height = height;
  desc.DepthOrArraySize = 1; desc.MipLevels = 1;
  desc.SampleDesc.Count = 1;
  /* (between two devices a render target: what every driver shares) */
  desc.Flags = two ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;
  for (i = 0; i < images; ++i) {
    desc.Format = sources[i].format;
    hr = ID3D12Device_CreateCommittedResource(producer, &heap,
        two ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE,
        &desc, D3D12_RESOURCE_STATE_COMMON, NULL, &IID_ID3D12Resource,
        (void **)&slot->produced[i]);
    if (FAILED(hr)) return hr;
    hr = open_on(producer, consumer, (IUnknown *)slot->produced[i],
        &IID_ID3D12Resource, (void **)&slot->consumed[i]);
    if (FAILED(hr)) return hr;
    slot->formats[i] = sources[i].format;
  }
  hr = ID3D12Device_CreateFence(producer, 0,
      two ? D3D12_FENCE_FLAG_SHARED : D3D12_FENCE_FLAG_NONE,
      &IID_ID3D12Fence, (void **)&slot->written);
  if (FAILED(hr)) return hr;
  hr = open_on(producer, consumer, (IUnknown *)slot->written,
      &IID_ID3D12Fence, (void **)&slot->written_consumer);
  if (FAILED(hr)) return hr;
  hr = ID3D12Device_CreateFence(consumer, 0,
      two ? D3D12_FENCE_FLAG_SHARED : D3D12_FENCE_FLAG_NONE,
      &IID_ID3D12Fence, (void **)&slot->returned);
  if (FAILED(hr)) return hr;
  hr = open_on(consumer, producer, (IUnknown *)slot->returned,
      &IID_ID3D12Fence, (void **)&slot->returned_producer);
  if (FAILED(hr)) return hr;
  hr = ID3D12Device_CreateFence(consumer, 0, D3D12_FENCE_FLAG_NONE,
      &IID_ID3D12Fence, (void **)&slot->frame);
  if (FAILED(hr)) return hr;
  hr = make_list(producer, &slot->producer_allocator, &slot->producer_list);
  if (FAILED(hr)) return hr;
  hr = make_list(consumer, &slot->consumer_allocator, &slot->consumer_list);
  if (FAILED(hr)) return hr;
  slot->event = CreateEventA(NULL, FALSE, FALSE, NULL);
  if (!slot->event) return HRESULT_FROM_WIN32(GetLastError());
  slot->width = width; slot->height = height; slot->images = images;
  return S_OK;
}

static void transition(ID3D12GraphicsCommandList *list, ID3D12Resource *resource,
    D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
  D3D12_RESOURCE_BARRIER barrier;
  if (before == after) return;
  memset(&barrier, 0, sizeof(barrier));
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = resource;
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = before;
  barrier.Transition.StateAfter = after;
  ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
}

/* The frontend's side of the textures, to or from the states they are
 * handed over in. */
static HRESULT consumer_states(struct xe_d3d12_share_slot *slot,
    ID3D12CommandQueue *queue, int hand) {
  ID3D12CommandList *execute;
  HRESULT hr;
  unsigned i;
  hr = ID3D12GraphicsCommandList_Reset(slot->consumer_list, slot->consumer_allocator, NULL);
  if (FAILED(hr)) return hr;
  for (i = 0; i < slot->images; ++i)
    transition(slot->consumer_list, slot->consumed[i],
        hand ? D3D12_RESOURCE_STATE_COMMON : slot->states[i],
        hand ? slot->states[i] : D3D12_RESOURCE_STATE_COMMON);
  hr = ID3D12GraphicsCommandList_Close(slot->consumer_list);
  if (FAILED(hr)) return hr;
  execute = (ID3D12CommandList *)slot->consumer_list;
  ID3D12CommandQueue_ExecuteCommandLists(queue, 1, &execute);
  return S_OK;
}

int xe_d3d12_share_frame(xe_d3d12_share *share, unsigned index,
    ID3D12Device *producer_device, ID3D12CommandQueue *producer_queue,
    ID3D12Device *consumer_device, ID3D12CommandQueue *consumer_queue,
    const struct xe_d3d12_share_source *sources, unsigned images,
    unsigned width, unsigned height, const D3D12_RESOURCE_STATES *states,
    struct xe_d3d12_shared_frame *frame) {
  struct xe_d3d12_share_slot *slot;
  ID3D12CommandList *execute;
  HRESULT hr;
  unsigned i;
  int same;
  if (!share || share->unsupported || index >= XE_D3D12_SHARE_SLOTS ||
      !producer_device || !producer_queue || !consumer_device || !consumer_queue ||
      !sources || !states || !frame || !images || images > XE_D3D12_SHARE_IMAGES ||
      !width || !height)
    return 0;
  slot = &share->slots[index];
  same = slot->producer_device == producer_device &&
      slot->consumer_device == consumer_device && slot->width == width &&
      slot->height == height && slot->images == images;
  for (i = 0; same && i < images; ++i)
    same = slot->formats[i] == sources[i].format && sources[i].resource != NULL;
  if (!same) {
    for (i = 0; i < images; ++i) if (!sources[i].resource) return 0;
    if (!release_slot(slot, 0)) return 0;
    hr = create_slot(slot, producer_device, consumer_device, sources, images, width, height);
    if (FAILED(hr)) {
      /* Two adapters, or a driver that shares nothing between devices. */
      share->last_error = hr;
      share->unsupported = 1;
      release_slot(slot, 0);
      return 0;
    }
  }
  /* The frontend said it is done with the last frame of this slot; what
   * both queues did for it is complete then. Where it is not (a frontend
   * that does not say, a GPU behind) this frame is not handed over:
   * nothing waits here. */
  if (!idle(slot, 0)) return 0;
  hr = ID3D12CommandAllocator_Reset(slot->consumer_allocator);
  if (SUCCEEDED(hr)) hr = ID3D12CommandAllocator_Reset(slot->producer_allocator);
  if (FAILED(hr)) { share->last_error = hr; return 0; }
  if (slot->handed) {
    hr = consumer_states(slot, consumer_queue, 0);
    if (FAILED(hr)) { share->last_error = hr; return 0; }
    hr = ID3D12CommandQueue_Signal(consumer_queue, slot->returned, slot->returned_value + 1);
    if (FAILED(hr)) { share->last_error = hr; return 0; }
    ++slot->returned_value;
    slot->handed = 0;
  }
  hr = ID3D12GraphicsCommandList_Reset(slot->producer_list, slot->producer_allocator, NULL);
  if (FAILED(hr)) { share->last_error = hr; return 0; }
  for (i = 0; i < images; ++i) {
    transition(slot->producer_list, sources[i].resource, sources[i].state,
        D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(slot->producer_list, slot->produced[i], D3D12_RESOURCE_STATE_COMMON,
        D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12GraphicsCommandList_CopyResource(slot->producer_list, slot->produced[i],
        sources[i].resource);
    transition(slot->producer_list, slot->produced[i], D3D12_RESOURCE_STATE_COPY_DEST,
        D3D12_RESOURCE_STATE_COMMON);
    transition(slot->producer_list, sources[i].resource,
        D3D12_RESOURCE_STATE_COPY_SOURCE, sources[i].state);
  }
  hr = ID3D12GraphicsCommandList_Close(slot->producer_list);
  if (FAILED(hr)) { share->last_error = hr; return 0; }
  /* The core's queue: after the frontend gave the textures back. */
  if (slot->returned_value) {
    hr = ID3D12CommandQueue_Wait(producer_queue, slot->returned_producer, slot->returned_value);
    if (FAILED(hr)) { share->last_error = hr; return 0; }
  }
  execute = (ID3D12CommandList *)slot->producer_list;
  ID3D12CommandQueue_ExecuteCommandLists(producer_queue, 1, &execute);
  hr = ID3D12CommandQueue_Signal(producer_queue, slot->written, slot->written_value + 1);
  if (FAILED(hr)) { share->last_error = hr; return 0; }
  ++slot->written_value;
  /* The frontend's queue: after the core's filled them. */
  hr = ID3D12CommandQueue_Wait(consumer_queue, slot->written_consumer, slot->written_value);
  if (FAILED(hr)) { share->last_error = hr; return 0; }
  for (i = 0; i < images; ++i) slot->states[i] = states[i];
  hr = consumer_states(slot, consumer_queue, 1);
  if (FAILED(hr)) { share->last_error = hr; return 0; }
  slot->handed = 1;
  hr = ID3D12CommandQueue_Signal(consumer_queue, slot->frame, slot->frame_value + 1);
  if (FAILED(hr)) { share->last_error = hr; return 0; }
  ++slot->frame_value;
  memset(frame, 0, sizeof(*frame));
  for (i = 0; i < images; ++i) frame->textures[i] = slot->consumed[i];
  frame->fence = slot->frame;
  frame->value = slot->frame_value;
  frame->written = slot->written;
  frame->written_value = slot->written_value;
  return 1;
}

void xe_d3d12_share_consumed(xe_d3d12_share *share, unsigned index,
    ID3D12CommandQueue *consumer_queue) {
  struct xe_d3d12_share_slot *slot;
  if (!share || index >= XE_D3D12_SHARE_SLOTS || !consumer_queue) return;
  slot = &share->slots[index];
  if (!slot->frame) return;
  if (SUCCEEDED(ID3D12CommandQueue_Signal(consumer_queue, slot->frame, slot->frame_value + 1)))
    ++slot->frame_value;
}
