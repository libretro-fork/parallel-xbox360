/* The upscaler's capture pass as Direct3D 12 runs it: the DXIL of
 * gpu/dxil/upscaler_capture.c, made here as the renderer makes it, against
 * the same arithmetic in C - the depth copied, the motion through a
 * projective map with jitter, the rectangle and the fill outside it, and
 * the first sample of a multisampled depth. MSVC C89. On WARP, or with
 * XE_D3D12_TEST_DEFAULT_ADAPTER defined on the default adapter. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#ifdef __MINGW32__
#include <directx/d3d12.h>
#else
#include <d3d12.h>
#endif
#include <dxgi1_4.h>
#define HEAP_CPU(heap, out) ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap, out)
#define HEAP_GPU(heap, out) ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap, out)
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libretro/core_upscaler.h"
#include "upscaler_capture.h"

#define W 64
#define H 48
static int failures;
#define CHECK(condition) do { if (!(condition)) { \
   printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)
#define HR(call) do { HRESULT hr_result = (call); if (FAILED(hr_result)) { \
   printf("HRESULT 0x%08lx at line %d\n", (unsigned long)hr_result, __LINE__); exit(1); } } while (0)

static ID3D12Device *device;
static ID3D12CommandQueue *queue;
static ID3D12CommandAllocator *allocator;
static ID3D12GraphicsCommandList *list;
static ID3D12Fence *fence;
static UINT64 fence_value;

static void submit(void)
{
   ID3D12CommandList *lists[1];
   HR(ID3D12GraphicsCommandList_Close(list));
   lists[0] = (ID3D12CommandList *)list;
   ID3D12CommandQueue_ExecuteCommandLists(queue, 1, lists);
   HR(ID3D12CommandQueue_Signal(queue, fence, ++fence_value));
   HR(ID3D12Fence_SetEventOnCompletion(fence, fence_value, NULL));
   HR(ID3D12CommandAllocator_Reset(allocator));
   HR(ID3D12GraphicsCommandList_Reset(list, allocator, NULL));
}

static void transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
   D3D12_RESOURCE_BARRIER barrier;
   memset(&barrier, 0, sizeof(barrier));
   barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   barrier.Transition.pResource = resource;
   barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   barrier.Transition.StateBefore = from;
   barrier.Transition.StateAfter = to;
   ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
}

static ID3D12Resource *texture(DXGI_FORMAT format, unsigned samples, D3D12_RESOURCE_FLAGS flags,
      D3D12_RESOURCE_STATES state)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *resource = NULL;
   memset(&heap, 0, sizeof(heap)); heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width = W; desc.Height = H; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
   desc.Format = format; desc.SampleDesc.Count = samples; desc.Flags = flags;
   HR(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc, state,
       NULL, &IID_ID3D12Resource, (void **)&resource));
   return resource;
}

static ID3D12Resource *buffer(UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state)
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

static float half_to_float(unsigned h)
{
   const int exponent = (int)((h >> 10) & 31), mantissa = (int)(h & 1023);
   double value;
   if (exponent == 0) value = ldexp((double)mantissa, -24);
   else value = ldexp((double)(mantissa + 1024), exponent - 25);
   return (float)((h & 0x8000) ? -value : value);
}

/* The shader's arithmetic. */
static void expect(const xe_upscaler_capture *c, int px, int py, float depth, float *motion)
{
   const float sx = ((float)px + 0.5f) * c->source_scale[0] + c->source_offset[0];
   const float sy = ((float)py + 0.5f) * c->source_scale[1] + c->source_offset[1];
   const float x = sx - c->jitter[0], y = sy - c->jitter[1];
   float then[4];
   int r;
   for (r = 0; r < 4; r++)
      then[r] = c->map[r] * x + c->map[4 + r] * y + c->map[8 + r] * depth + c->map[12 + r];
   motion[0] = motion[1] = 0.f;
   if (then[3] > 0.f)
   {
      motion[0] = (then[0] / then[3] - x) * c->motion_scale[0];
      motion[1] = (then[1] / then[3] - y) * c->motion_scale[1];
   }
}

static float source_depth(int x, int y)
{
   return 0.25f + 0.5f * (float)x / W + 0.125f * (float)y / H;
}

int main(void)
{
   D3D12_COMMAND_QUEUE_DESC queue_desc;
   D3D12_DESCRIPTOR_HEAP_DESC heap_desc;
   D3D12_DESCRIPTOR_RANGE ranges[3];
   D3D12_ROOT_PARAMETER parameters[4];
   D3D12_ROOT_SIGNATURE_DESC signature_desc;
   D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc;
   D3D12_SHADER_RESOURCE_VIEW_DESC srv;
   D3D12_UNORDERED_ACCESS_VIEW_DESC uav;
   D3D12_DEPTH_STENCIL_VIEW_DESC dsv;
   D3D12_CPU_DESCRIPTOR_HANDLE cpu, dsv_cpu, at;
   D3D12_GPU_DESCRIPTOR_HANDLE gpu, table;
   D3D12_PLACED_SUBRESOURCE_FOOTPRINT depth_layout, motion_layout, float_layout;
   D3D12_RESOURCE_DESC desc;
   D3D12_TEXTURE_COPY_LOCATION from, to;
   D3D12_RANGE none;
   ID3D12DescriptorHeap *heap, *dsv_heap;
   ID3D12RootSignature *signature;
   ID3D12PipelineState *pipelines[2];
   ID3D12Resource *depth, *depth_ms, *out_motion, *out_depth, *upload, *read_motion, *read_depth;
   ID3DBlob *blob = NULL, *errors = NULL;
   XeDxilShaderBinary binaries[2];
   xe_upscaler_capture capture;
   xe_upscaler_resolve resolve;
   /* rows: a shift, parallax by depth, and a w that varies over x */
   static const double map[16] = {
      1.0, 0.0, 40.0, 3.0,
      0.0, 1.0, 10.0, -2.0,
      0.0, 0.0, 1.0, 0.0,
      0.001, 0.0, 0.0, 1.0};
   static const double still[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
   UINT64 depth_size, motion_size, float_size;
   UINT increment;
   float motion[2], worst = 0.f;
   void *mapped;
   const unsigned char *motion_bytes, *depth_bytes;
   int x, y, i;
#ifndef XE_D3D12_TEST_DEFAULT_ADAPTER
   IDXGIFactory4 *factory = NULL;
   IDXGIAdapter *adapter = NULL;
   HR(CreateDXGIFactory1(&IID_IDXGIFactory4, (void **)&factory));
   HR(IDXGIFactory4_EnumWarpAdapter(factory, &IID_IDXGIAdapter, (void **)&adapter));
   HR(D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device));
#else
   HR(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device));
#endif
   memset(&queue_desc, 0, sizeof(queue_desc));
   queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
   HR(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
   HR(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT,
       &IID_ID3D12CommandAllocator, (void **)&allocator));
   HR(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL,
       &IID_ID3D12GraphicsCommandList, (void **)&list));
   HR(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));

   /* As the renderer binds it (d3d12_upscaler.cc). b0: the 128 bytes of
    * constants; t0: the depth; u0, u1: what is written, a table each. */
   memset(ranges, 0, sizeof(ranges));
   ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[0].NumDescriptors = 1;
   ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; ranges[1].NumDescriptors = 1;
   ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; ranges[2].NumDescriptors = 1;
   ranges[2].BaseShaderRegister = 1;
   memset(parameters, 0, sizeof(parameters));
   parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
   parameters[0].Constants.Num32BitValues = sizeof(capture) / 4;
   for (i = 0; i < 3; i++)
   {
      parameters[1 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      parameters[1 + i].DescriptorTable.NumDescriptorRanges = 1;
      parameters[1 + i].DescriptorTable.pDescriptorRanges = &ranges[i];
   }
   memset(&signature_desc, 0, sizeof(signature_desc));
   signature_desc.NumParameters = 4; signature_desc.pParameters = parameters;
   HR(D3D12SerializeRootSignature(&signature_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors));
   HR(ID3D12Device_CreateRootSignature(device, 0, ID3D10Blob_GetBufferPointer(blob),
       ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature, (void **)&signature));
   memset(binaries, 0, sizeof(binaries));
   for (i = 0; i < 2; i++)
   {
      CHECK(xe_dxil_build_upscaler_capture(i, &binaries[i]));
      if (failures) return 1;
      memset(&pipeline_desc, 0, sizeof(pipeline_desc));
      pipeline_desc.pRootSignature = signature;
      pipeline_desc.CS.pShaderBytecode = binaries[i].data;
      pipeline_desc.CS.BytecodeLength = binaries[i].size;
      HR(ID3D12Device_CreateComputePipelineState(device, &pipeline_desc, &IID_ID3D12PipelineState,
          (void **)&pipelines[i]));
   }

   depth = texture(DXGI_FORMAT_D32_FLOAT, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_COPY_DEST);
   depth_ms = texture(DXGI_FORMAT_D32_FLOAT, 4, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
   out_motion = texture(DXGI_FORMAT_R16G16_FLOAT, 1, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
   out_depth = texture(DXGI_FORMAT_R32_FLOAT, 1, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
   memset(&desc, 0, sizeof(desc));
   desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width = W; desc.Height = H; desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.SampleDesc.Count = 1;
   desc.Format = DXGI_FORMAT_D32_FLOAT; desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
   ID3D12Device_GetCopyableFootprints(device, &desc, 0, 1, 0, &depth_layout, NULL, NULL, &depth_size);
   desc.Format = DXGI_FORMAT_R16G16_FLOAT; desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
   ID3D12Device_GetCopyableFootprints(device, &desc, 0, 1, 0, &motion_layout, NULL, NULL, &motion_size);
   desc.Format = DXGI_FORMAT_R32_FLOAT;
   ID3D12Device_GetCopyableFootprints(device, &desc, 0, 1, 0, &float_layout, NULL, NULL, &float_size);
   upload = buffer(depth_size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
   read_motion = buffer(motion_size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
   read_depth = buffer(float_size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);

   memset(&heap_desc, 0, sizeof(heap_desc));
   heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.NumDescriptors = 4;
   heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
   HR(ID3D12Device_CreateDescriptorHeap(device, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&heap));
   heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; heap_desc.NumDescriptors = 1;
   heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
   HR(ID3D12Device_CreateDescriptorHeap(device, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&dsv_heap));
   increment = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
   HEAP_CPU(heap, &cpu); HEAP_GPU(heap, &gpu); HEAP_CPU(dsv_heap, &dsv_cpu);
   memset(&srv, 0, sizeof(srv));
   srv.Format = DXGI_FORMAT_R32_FLOAT;
   srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; srv.Texture2D.MipLevels = 1;
   at = cpu;
   ID3D12Device_CreateShaderResourceView(device, depth, &srv, at);
   srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
   at.ptr = cpu.ptr + increment;
   ID3D12Device_CreateShaderResourceView(device, depth_ms, &srv, at);
   memset(&uav, 0, sizeof(uav));
   uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
   uav.Format = DXGI_FORMAT_R16G16_FLOAT; at.ptr = cpu.ptr + 2 * increment;
   ID3D12Device_CreateUnorderedAccessView(device, out_motion, NULL, &uav, at);
   uav.Format = DXGI_FORMAT_R32_FLOAT; at.ptr = cpu.ptr + 3 * increment;
   ID3D12Device_CreateUnorderedAccessView(device, out_depth, NULL, &uav, at);
   memset(&dsv, 0, sizeof(dsv));
   dsv.Format = DXGI_FORMAT_D32_FLOAT; dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS;
   ID3D12Device_CreateDepthStencilView(device, depth_ms, &dsv, dsv_cpu);

   /* depth: a ramp in the plain texture, 0.75 in the multisampled one */
   none.Begin = none.End = 0;
   HR(ID3D12Resource_Map(upload, 0, &none, &mapped));
   for (y = 0; y < H; y++)
      for (x = 0; x < W; x++)
      {
         const float value = source_depth(x, y);
         memcpy((unsigned char *)mapped + depth_layout.Offset + (size_t)y * depth_layout.Footprint.RowPitch +
             (size_t)x * 4, &value, 4);
      }
   ID3D12Resource_Unmap(upload, 0, NULL);
   memset(&from, 0, sizeof(from)); memset(&to, 0, sizeof(to));
   from.pResource = upload; from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   from.PlacedFootprint = depth_layout;
   to.pResource = depth; to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, 0, 0, 0, &from, NULL);
   ID3D12GraphicsCommandList_ClearDepthStencilView(list, dsv_cpu, D3D12_CLEAR_FLAG_DEPTH, 0.75f, 0, 0, NULL);
   transition(depth, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
   transition(depth_ms, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
   submit();
   HR(ID3D12Resource_Map(read_motion, 0, NULL, &mapped));
   motion_bytes = (const unsigned char *)mapped + motion_layout.Offset;
   HR(ID3D12Resource_Map(read_depth, 0, NULL, &mapped));
   depth_bytes = (const unsigned char *)mapped + float_layout.Offset;

#define RUN(pipeline_index) \
   ID3D12GraphicsCommandList_SetDescriptorHeaps(list, 1, &heap); \
   ID3D12GraphicsCommandList_SetComputeRootSignature(list, signature); \
   ID3D12GraphicsCommandList_SetPipelineState(list, pipelines[pipeline_index]); \
   ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(list, 0, sizeof(capture) / 4, &capture, 0); \
   table.ptr = gpu.ptr + (UINT64)(pipeline_index) * increment; \
   ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(list, 1, table); \
   table.ptr = gpu.ptr + 2 * (UINT64)increment; \
   ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(list, 2, table); \
   table.ptr = gpu.ptr + 3 * (UINT64)increment; \
   ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(list, 3, table); \
   ID3D12GraphicsCommandList_Dispatch(list, \
       (UINT)((capture.flags & XE_UPSCALER_CAPTURE_FILL ? W : capture.rect[2] - capture.rect[0]) + 7) / 8, \
       (UINT)((capture.flags & XE_UPSCALER_CAPTURE_FILL ? H : capture.rect[3] - capture.rect[1]) + 7) / 8, 1); \
   transition(out_motion, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE); \
   transition(out_depth, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE); \
   from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; from.SubresourceIndex = 0; \
   to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; \
   from.pResource = out_motion; to.pResource = read_motion; to.PlacedFootprint = motion_layout; \
   ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, 0, 0, 0, &from, NULL); \
   from.pResource = out_depth; to.pResource = read_depth; to.PlacedFootprint = float_layout; \
   ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, 0, 0, 0, &from, NULL); \
   transition(out_motion, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); \
   transition(out_depth, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); \
   submit();
#define MOTION(px, py, channel) half_to_float((unsigned)motion_bytes[(size_t)(py) * motion_layout.Footprint.RowPitch + \
   (size_t)(px) * 4 + (channel) * 2] | ((unsigned)motion_bytes[(size_t)(py) * motion_layout.Footprint.RowPitch + \
   (size_t)(px) * 4 + (channel) * 2 + 1] << 8))
#define DEPTH(px, py) (*(const float *)(depth_bytes + (size_t)(py) * float_layout.Footprint.RowPitch + (size_t)(px) * 4))

   /* 1: a rectangle of the picture, the rest filled. The render target is
    * the output's size at 1x, a picture of W x H. */
   memset(&resolve, 0, sizeof(resolve));
   resolve.x0 = 8; resolve.y0 = 8; resolve.x1 = 56; resolve.y1 = 40;
   resolve.picture_width = W; resolve.picture_height = H;
   resolve.scale_x = resolve.scale_y = 1;
   resolve.source_width = W; resolve.source_height = H;
   resolve.output_width = W; resolve.output_height = H;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, 0.3f, -0.2f,
       XE_UPSCALER_CAPTURE_FILL, 1.f, NULL, NULL));
   RUN(0)
   for (y = 0; y < H; y++)
      for (x = 0; x < W; x++)
      {
         const float mx = MOTION(x, y, 0), my = MOTION(x, y, 1);
         if (x >= 8 && x < 56 && y >= 8 && y < 40)
         {
            float error;
            expect(&capture, x, y, source_depth(x, y), motion);
            error = (float)fabs(mx - motion[0]);
            if ((float)fabs(my - motion[1]) > error) error = (float)fabs(my - motion[1]);
            if (error > worst) worst = error;
            CHECK(DEPTH(x, y) == source_depth(x, y));
         }
         else
            CHECK(mx == 0.f && my == 0.f && DEPTH(x, y) == 1.f);
      }
   printf("plain: worst motion error %.4f px (half floats)\n", worst);
   CHECK(worst < 0.04f);
   expect(&capture, 30, 20, source_depth(30, 20), motion);
   CHECK(fabs(motion[0]) > 10.0 && fabs(motion[1]) > 1.0);

   /* 2: another rectangle without the fill: the first stays around it */
   resolve.x0 = 0; resolve.y0 = 0; resolve.x1 = 16; resolve.y1 = 16;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, still, 0.f, 0.f, 0, 0.f, NULL, NULL));
   RUN(0)
   CHECK(MOTION(4, 4, 0) == 0.f && DEPTH(4, 4) == source_depth(4, 4));
   CHECK(DEPTH(4, 20) == 1.f);
   CHECK(DEPTH(30, 20) == source_depth(30, 20) && MOTION(30, 20, 0) != 0.f);

   /* 3: a multisampled depth, a window offset and twice the scale */
   resolve.x0 = 0; resolve.y0 = H / 4; resolve.x1 = W / 2; resolve.y1 = H / 2;
   resolve.window_y = -(H / 4);
   resolve.picture_width = W / 2; resolve.picture_height = H / 2;
   resolve.scale_x = resolve.scale_y = 2;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, -0.4f, 0.1f,
       XE_UPSCALER_CAPTURE_FILL, 0.f, NULL, NULL));
   CHECK(capture.rect[1] == H / 2 && capture.rect[3] == H);
   RUN(1)
   worst = 0.f;
   for (y = 0; y < H; y++)
      for (x = 0; x < W; x++)
      {
         const float mx = MOTION(x, y, 0), my = MOTION(x, y, 1);
         if (y >= H / 2)
         {
            float error;
            expect(&capture, x, y, 0.75f, motion);
            error = (float)fabs(mx - motion[0]);
            if ((float)fabs(my - motion[1]) > error) error = (float)fabs(my - motion[1]);
            if (error > worst) worst = error;
            CHECK(DEPTH(x, y) == 0.75f);
         }
         else
            CHECK(mx == 0.f && my == 0.f && DEPTH(x, y) == 0.f);
      }
   printf("multisampled: worst motion error %.4f px\n", worst);
   CHECK(worst < 0.04f);

   /* 4: which way it goes, in numbers: from where a surface is to where it
    * was (libretro.h, motion_vectors). All moved right by 2 and up by 3. */
   {
      double moved[16];
      memcpy(moved, still, sizeof(moved));
      moved[3] = -2.0; moved[7] = 3.0;
      resolve.x0 = resolve.y0 = 0; resolve.x1 = W; resolve.y1 = H;
      resolve.window_y = 0;
      resolve.picture_width = W; resolve.picture_height = H;
      resolve.scale_x = resolve.scale_y = 1;
      CHECK(xe_upscaler_capture_setup(&capture, &resolve, moved, 0.f, 0.f,
          XE_UPSCALER_CAPTURE_FILL, 1.f, NULL, NULL));
      RUN(0)
      CHECK(MOTION(4, 4, 0) == -2.f && MOTION(4, 4, 1) == 3.f);
      CHECK(MOTION(30, 20, 0) == -2.f && MOTION(30, 20, 1) == 3.f);
   }

   if (failures) { printf("%d failure(s)\n", failures); return 1; }
   printf("upscaler capture DXIL: all passed\n");
   return 0;
}
