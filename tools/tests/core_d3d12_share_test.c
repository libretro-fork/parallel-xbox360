/* Frames through core_d3d12_share.c on a real device: the picture, its
 * motion vectors and its depth copied on one queue and read on another,
 * six frames over two slots, with a picture alone, a change of size, a
 * frontend queue that is behind and the release. One device and two queues, as the core and the frontend
 * are in one process; then two devices where the adapter gives two.
 * MSVC C89. On WARP, or with XE_D3D12_TEST_DEFAULT_ADAPTER defined on the
 * default adapter. */
#define COBJMACROS
#include "core_d3d12_share.h"
#include <dxgi1_4.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(condition) do { if (!(condition)) { \
   printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)
#define HR(call) do { HRESULT hr_result = (call); if (FAILED(hr_result)) { \
   printf("HRESULT 0x%08lx at line %d\n", (unsigned long)hr_result, __LINE__); exit(1); } } while (0)

static const DXGI_FORMAT formats[XE_D3D12_SHARE_IMAGES] = {
   DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT};
static const D3D12_RESOURCE_STATES rest[XE_D3D12_SHARE_IMAGES] = {
   D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
   D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
static const D3D12_RESOURCE_STATES handed[XE_D3D12_SHARE_IMAGES] = {
   D3D12_RESOURCE_STATE_COPY_SOURCE,
   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};

/* A queue with a list of its own, run and awaited at once. */
struct side {
   ID3D12Device *device;
   ID3D12CommandQueue *queue;
   ID3D12CommandAllocator *allocator;
   ID3D12GraphicsCommandList *list;
   ID3D12Fence *fence;
   UINT64 value;
};

static void side_init(struct side *s, ID3D12Device *device)
{
   D3D12_COMMAND_QUEUE_DESC desc;
   memset(s, 0, sizeof(*s));
   s->device = device;
   memset(&desc, 0, sizeof(desc));
   desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
   HR(ID3D12Device_CreateCommandQueue(device, &desc, &IID_ID3D12CommandQueue, (void **)&s->queue));
   HR(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT,
       &IID_ID3D12CommandAllocator, (void **)&s->allocator));
   HR(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, s->allocator, NULL,
       &IID_ID3D12GraphicsCommandList, (void **)&s->list));
   HR(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&s->fence));
}

static void side_run(struct side *s)
{
   ID3D12CommandList *lists[1];
   HR(ID3D12GraphicsCommandList_Close(s->list));
   lists[0] = (ID3D12CommandList *)s->list;
   ID3D12CommandQueue_ExecuteCommandLists(s->queue, 1, lists);
   HR(ID3D12CommandQueue_Signal(s->queue, s->fence, ++s->value));
   HR(ID3D12Fence_SetEventOnCompletion(s->fence, s->value, NULL));
   HR(ID3D12CommandAllocator_Reset(s->allocator));
   HR(ID3D12GraphicsCommandList_Reset(s->list, s->allocator, NULL));
}

static void side_free(struct side *s)
{
   ID3D12Fence_Release(s->fence);
   ID3D12GraphicsCommandList_Release(s->list);
   ID3D12CommandAllocator_Release(s->allocator);
   ID3D12CommandQueue_Release(s->queue);
}

static void transition(ID3D12GraphicsCommandList *list, ID3D12Resource *resource,
      D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
   D3D12_RESOURCE_BARRIER barrier;
   if (from == to) return;
   memset(&barrier, 0, sizeof(barrier));
   barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   barrier.Transition.pResource = resource;
   barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   barrier.Transition.StateBefore = from;
   barrier.Transition.StateAfter = to;
   ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
}

static void texture_desc(D3D12_RESOURCE_DESC *desc, DXGI_FORMAT format, unsigned width, unsigned height)
{
   memset(desc, 0, sizeof(*desc));
   desc->Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc->Width = width; desc->Height = height; desc->DepthOrArraySize = 1; desc->MipLevels = 1;
   desc->Format = format; desc->SampleDesc.Count = 1;
}

static ID3D12Resource *buffer(ID3D12Device *device, UINT64 size, D3D12_HEAP_TYPE type,
      D3D12_RESOURCE_STATES state)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *resource = NULL;
   memset(&heap, 0, sizeof(heap)); heap.Type = type;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width = size; desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
   desc.SampleDesc.Count = 1; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   HR(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc, state,
       NULL, &IID_ID3D12Resource, (void **)&resource));
   return resource;
}

/* Every texel of every image of every frame is another word. */
static unsigned texel(unsigned frame, unsigned image, unsigned x, unsigned y)
{
   return (frame << 24) | (image << 20) | (y << 8) | x;
}

/* 1 passed, 0 failed, -1 the two devices share nothing. */
static int frames(ID3D12Device *producer_device, ID3D12Device *consumer_device)
{
   static xe_d3d12_share share;
   struct side producer, consumer;
   struct xe_d3d12_share_source sources[XE_D3D12_SHARE_IMAGES];
   struct xe_d3d12_shared_frame shared;
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout;
   D3D12_TEXTURE_COPY_LOCATION from, to;
   D3D12_RANGE none;
   ID3D12Resource *textures[XE_D3D12_SHARE_IMAGES], *upload, *readback;
   ID3D12Fence *gate = NULL;
   UINT64 size;
   unsigned char *mapped;
   unsigned frame, image, images, slot, width = 0, height = 0, x, y, word, wrong;
   int before = failures, result;
   side_init(&producer, producer_device);
   side_init(&consumer, consumer_device);
   memset(&share, 0, sizeof(share));
   memset(textures, 0, sizeof(textures));
   memset(&heap, 0, sizeof(heap)); heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   none.Begin = none.End = 0;
   upload = readback = NULL;
   for (frame = 0; frame < 6; frame++)
   {
      const unsigned w = frame < 4 ? 64 : 32, h = frame < 4 ? 48 : 16;
      slot = frame % 2;
      images = frame == 2 ? 1 : XE_D3D12_SHARE_IMAGES;
      if (w != width)
      {
         /* The core's pictures changed size. */
         for (image = 0; image < XE_D3D12_SHARE_IMAGES; image++)
         {
            if (textures[image]) ID3D12Resource_Release(textures[image]);
            texture_desc(&desc, formats[image], w, h);
            if (image) desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            HR(ID3D12Device_CreateCommittedResource(producer_device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                rest[image], NULL, &IID_ID3D12Resource, (void **)&textures[image]));
         }
         if (upload) { ID3D12Resource_Release(upload); ID3D12Resource_Release(readback); }
         texture_desc(&desc, formats[0], w, h);
         ID3D12Device_GetCopyableFootprints(producer_device, &desc, 0, 1, 0, &layout, NULL, NULL, &size);
         upload = buffer(producer_device, size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
         readback = buffer(consumer_device, size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
         width = w; height = h;
      }
      /* What the core drew this frame (all three are four bytes a texel). */
      for (image = 0; image < XE_D3D12_SHARE_IMAGES; image++)
      {
         HR(ID3D12Resource_Map(upload, 0, &none, (void **)&mapped));
         for (y = 0; y < height; y++)
            for (x = 0; x < width; x++)
            {
               word = texel(frame, image, x, y);
               memcpy(mapped + layout.Offset + (size_t)y * layout.Footprint.RowPitch + (size_t)x * 4, &word, 4);
            }
         ID3D12Resource_Unmap(upload, 0, NULL);
         memset(&from, 0, sizeof(from)); memset(&to, 0, sizeof(to));
         from.pResource = upload; from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
         from.PlacedFootprint = layout; from.PlacedFootprint.Footprint.Format = formats[image];
         to.pResource = textures[image]; to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         transition(producer.list, textures[image], rest[image], D3D12_RESOURCE_STATE_COPY_DEST);
         ID3D12GraphicsCommandList_CopyTextureRegion(producer.list, &to, 0, 0, 0, &from, NULL);
         transition(producer.list, textures[image], D3D12_RESOURCE_STATE_COPY_DEST, rest[image]);
         side_run(&producer);
         sources[image].resource = textures[image];
         sources[image].format = formats[image];
         sources[image].state = rest[image];
      }
      memset(&shared, 0, sizeof(shared));
      result = xe_d3d12_share_frame(&share, slot, producer_device, producer.queue,
          consumer_device, consumer.queue, sources, images, width, height, handed, &shared);
      if (!result && share.unsupported && !frame)
      {
         printf("  the devices share nothing (0x%08lx)\n", (unsigned long)share.last_error);
         CHECK(xe_d3d12_share_release(&share, 0));
         side_free(&producer); side_free(&consumer);
         for (image = 0; image < XE_D3D12_SHARE_IMAGES; image++) ID3D12Resource_Release(textures[image]);
         ID3D12Resource_Release(upload); ID3D12Resource_Release(readback);
         return -1;
      }
      CHECK(result);
      if (!result) break;
      CHECK(shared.fence && shared.value && shared.written && shared.written_value);
      CHECK(shared.textures[0] && (images == 1 ? !shared.textures[1] : shared.textures[2] != NULL));
      /* The frontend: reads each in the state it was handed over in, on
       * its own queue, which the share has made wait for the copy. */
      for (image = 0; image < images; image++)
      {
         memset(&from, 0, sizeof(from)); memset(&to, 0, sizeof(to));
         from.pResource = shared.textures[image]; from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         to.pResource = readback; to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
         to.PlacedFootprint = layout; to.PlacedFootprint.Footprint.Format = formats[image];
         transition(consumer.list, shared.textures[image], handed[image], D3D12_RESOURCE_STATE_COPY_SOURCE);
         ID3D12GraphicsCommandList_CopyTextureRegion(consumer.list, &to, 0, 0, 0, &from, NULL);
         transition(consumer.list, shared.textures[image], D3D12_RESOURCE_STATE_COPY_SOURCE, handed[image]);
         side_run(&consumer);
         CHECK(ID3D12Fence_GetCompletedValue(shared.fence) >= shared.value);
         CHECK(ID3D12Fence_GetCompletedValue(shared.written) >= shared.written_value);
         HR(ID3D12Resource_Map(readback, 0, NULL, (void **)&mapped));
         wrong = 0;
         for (y = 0; y < height; y++)
            for (x = 0; x < width; x++)
            {
               memcpy(&word, mapped + layout.Offset + (size_t)y * layout.Footprint.RowPitch + (size_t)x * 4, 4);
               if (word != texel(frame, image, x, y)) wrong++;
            }
         ID3D12Resource_Unmap(readback, 0, &none);
         if (wrong) printf("  frame %u image %u: %u texels wrong\n", frame, image, wrong);
         CHECK(!wrong);
      }
      /* A version 1 frontend copied it before returning. */
      if (frame == 3) xe_d3d12_share_consumed(&share, slot, consumer.queue);
   }
   CHECK(share.slots[0].width == 32 && share.slots[1].width == 32 && share.slots[0].images == 3);
   /* A frontend queue that is behind: the slot's next frame is refused at
    * once, nothing in flight is freed, and the slot serves again once the
    * queue has caught up. */
   HR(ID3D12Device_CreateFence(consumer_device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&gate));
   HR(ID3D12CommandQueue_Wait(consumer.queue, gate, 1));
   CHECK(xe_d3d12_share_frame(&share, 0, producer_device, producer.queue,
       consumer_device, consumer.queue, sources, 3, width, height, handed, &shared));
   CHECK(!xe_d3d12_share_frame(&share, 0, producer_device, producer.queue,
       consumer_device, consumer.queue, sources, 3, width, height, handed, &shared));
   CHECK(!share.unsupported);
   CHECK(!xe_d3d12_share_release(&share, 0) && share.slots[0].produced[0] && !share.slots[1].produced[0]);
   HR(ID3D12Fence_Signal(gate, 1));
   side_run(&consumer);
   CHECK(xe_d3d12_share_frame(&share, 0, producer_device, producer.queue,
       consumer_device, consumer.queue, sources, 3, width, height, handed, &shared));
   side_run(&consumer);
   CHECK(ID3D12Fence_GetCompletedValue(shared.fence) >= shared.value);
   ID3D12Fence_Release(gate);
   CHECK(!xe_d3d12_share_frame(&share, XE_D3D12_SHARE_SLOTS, producer_device, producer.queue,
       consumer_device, consumer.queue, sources, 3, width, height, handed, &shared));
   CHECK(!xe_d3d12_share_frame(&share, 0, producer_device, producer.queue,
       consumer_device, consumer.queue, sources, 4, width, height, handed, &shared));
   CHECK(xe_d3d12_share_release(&share, XE_D3D12_SHARE_TIMEOUT_MS));
   CHECK(!share.slots[0].produced[0] && !share.slots[1].frame && !share.slots[0].event);
   for (image = 0; image < XE_D3D12_SHARE_IMAGES; image++) ID3D12Resource_Release(textures[image]);
   ID3D12Resource_Release(upload); ID3D12Resource_Release(readback);
   side_free(&producer); side_free(&consumer);
   return failures == before;
}

int main(void)
{
   ID3D12Device *device = NULL;
   int result;
#ifndef XE_D3D12_TEST_DEFAULT_ADAPTER
   IDXGIFactory4 *factory = NULL;
   IDXGIAdapter *adapter = NULL, *other = NULL;
   ID3D12Device *second = NULL;
   HR(CreateDXGIFactory1(&IID_IDXGIFactory4, (void **)&factory));
   HR(IDXGIFactory4_EnumWarpAdapter(factory, &IID_IDXGIAdapter, (void **)&adapter));
   HR(D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device));
#else
   HR(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device));
#endif
   printf("one device, two queues\n");
   result = frames(device, device);
   CHECK(result == 1);
#ifndef XE_D3D12_TEST_DEFAULT_ADAPTER
   /* Another adapter's device where there is one: refused, or its frames
    * arrive. (The same adapter gives the same device again.) */
   if (SUCCEEDED(IDXGIFactory4_EnumAdapters(factory, 0, &other)) && other &&
       SUCCEEDED(D3D12CreateDevice((IUnknown *)other, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device,
           (void **)&second)) && second && second != device)
   {
      printf("two devices\n");
      result = frames(device, second);
      CHECK(result != 0);
   }
   if (second) ID3D12Device_Release(second);
   if (other) IDXGIAdapter_Release(other);
   IDXGIAdapter_Release(adapter);
   IDXGIFactory4_Release(factory);
#endif
   ID3D12Device_Release(device);
   if (failures) { printf("%d failure(s)\n", failures); return 1; }
   printf("D3D12 shared frames: all passed\n");
   return 0;
}
