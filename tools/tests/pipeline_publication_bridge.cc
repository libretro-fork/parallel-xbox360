/* Actual native entry/header ABI only; no device, frontend or pipeline API. */
#ifndef XE_PIPELINE_VULKAN_ONLY
#include "xenia/gpu/d3d12/pipeline_cache.h"
#endif
#include "xenia/gpu/vulkan/vulkan_pipeline_cache.h"
#include <type_traits>
#include <utility>
#ifndef XE_PIPELINE_VULKAN_ONLY
namespace xe {namespace gpu {namespace d3d12 {
struct PipelinePublicationTest {
  static PipelineCache::Pipeline *make(){return new PipelineCache::Pipeline;}
  static PipelineCache::Pipeline *cast(void *p){return static_cast<PipelineCache::Pipeline*>(p);}
  static xe_pipeline_publication *state(void *p){return &cast(p)->publication;}
  static void destroy(void *p){delete cast(p);}
  static unsigned size(){return sizeof(PipelineCache::Pipeline);}
  static bool noncopyable(){return !std::is_copy_constructible<PipelineCache::Pipeline>::value;}
};
}}}
using NativeD3D=xe::gpu::d3d12::PipelinePublicationTest;
#endif
using NativeVK=xe::gpu::vulkan::VulkanPipelineCache;
extern "C" void *xe_pipeline_native_new(unsigned backend){
  if(backend) return new NativeVK::Pipeline;
#ifndef XE_PIPELINE_VULKAN_ONLY
  return NativeD3D::make();
#else
  return nullptr;
#endif
}
extern "C" void xe_pipeline_native_free(unsigned backend,void *p){
  if(backend) delete static_cast<NativeVK::Pipeline*>(p);
#ifndef XE_PIPELINE_VULKAN_ONLY
  else NativeD3D::destroy(p);
#endif
}
extern "C" xe_pipeline_publication *xe_pipeline_native_state(unsigned backend,void *p){
  if(backend) return &static_cast<NativeVK::Pipeline*>(p)->publication;
#ifndef XE_PIPELINE_VULKAN_ONLY
  return NativeD3D::state(p);
#else
  return nullptr;
#endif
}
extern "C" uint64_t xe_pipeline_native_draw(unsigned backend,void *p){
  if(backend) return (uint64_t)(VkPipeline)xe_pipeline_handle_load(&static_cast<NativeVK::Pipeline*>(p)->publication);
#ifndef XE_PIPELINE_VULKAN_ONLY
  return (uint64_t)(uintptr_t)xe::gpu::d3d12::PipelineCache::GetD3D12PipelineByHandle(p);
#else
  return 0;
#endif
}
extern "C" int xe_pipeline_native_noncopyable(unsigned backend){
  if(!backend) {
#ifndef XE_PIPELINE_VULKAN_ONLY
    return NativeD3D::noncopyable();
#else
    return 0;
#endif
  }
  return !std::is_copy_constructible_v<NativeVK::Pipeline> &&
      !std::is_move_constructible_v<NativeVK::Pipeline>;
}
extern "C" unsigned xe_pipeline_native_size(unsigned backend){
  if(backend) return static_cast<unsigned>(sizeof(NativeVK::Pipeline));
#ifndef XE_PIPELINE_VULKAN_ONLY
  return NativeD3D::size();
#else
  return 0;
#endif
}
