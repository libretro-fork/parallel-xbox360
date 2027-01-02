/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_D3D12_PIPELINE_CACHE_H_
#define XENIA_GPU_D3D12_PIPELINE_CACHE_H_

#include "libretro/core_pipeline_publication.h"
#include "libretro/core_ready_owned.h"
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include "xenia/base/host_path.h"
#include "xenia/base/assert.h"
#include "xenia/base/key_table.h"
#include "xenia/base/platform.h"
#include "xenia/base/string_buffer.h"
#include "xenia/base/threading.h"
#include "xenia/gpu/d3d12/d3d12_render_target_cache.h"
#include "xenia/gpu/gpu_flags.h"
#include "xenia/gpu/dxil/depth_only.h"
#include "xenia/gpu/dxil/rov_depth.h"
#include "xenia/gpu/dxil/guest_vertex_stage.h"
#include "xenia/gpu/dxil/guest_pixel_stage.h"
#include "xenia/gpu/guest_spirv_shader_cache.h"
#include "xenia/gpu/pipeline_creation_queue.h"
#include "xenia/gpu/primitive_processor.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/shader_storage.h"
#include "xenia/gpu/shader_translator.h"
#include "xenia/gpu/xenos.h"
#include "xenia/ui/d3d12/d3d12_api.h"

namespace xe {
namespace gpu {

class SpirvShader;
class SpirvShaderTranslator;

namespace d3d12 {

class D3D12CommandProcessor;

class PipelineCache : public GuestSpirvShaderCache::Host {
 public:
  PipelineCache(D3D12CommandProcessor& command_processor,
                const RegisterFile& register_file,
                const D3D12RenderTargetCache& render_target_cache,
                bool zpd_hybrid_supported);
  ~PipelineCache();

  bool Initialize();
  void Shutdown();
  // No ClearCache because it's undesirable with the persistent shader storage
  // (if the storage is reloaded, effectively nothing is cleared, while the call
  // takes a long time, and if it's not, there will be heavy stuttering for the
  // rest of the execution of the guest).

  void InitializeShaderStorage(const xe::HostPath& cache_root,
                               uint32_t title_id, bool blocking);
  void ShutdownShaderStorage();

  void EndSubmission();
  void AwaitPipeline(const void* handle);
  // For want of this pipeline. Those with the most of it are made first.
  void OnDrawLeftOut(void* handle, uint32_t frame);

  SpirvShader* LoadShader(xenos::ShaderType shader_type,
                          const uint32_t* host_address, uint32_t dword_count);
  // Analyze shader microcode on the translator thread.
  void AnalyzeShaderUcode(Shader& shader) {
    if (!shader.is_ucode_analyzed()) {
      shader.AnalyzeUcode(ucode_disasm_buffer_);
    }
  }

  // Retrieves the shader modification for the current state. The shader must
  // have microcode analyzed. Returns a SpirvShaderTranslator::Modification
  // value raw (as uint64_t) to keep glslang out of this header.
  uint64_t GetCurrentSpirvVertexShaderModification(
      const Shader& shader,
      Shader::HostVertexShaderType host_vertex_shader_type,
      uint32_t interpolator_mask) const;
  uint64_t GetCurrentSpirvPixelShaderModification(
      const Shader& shader, uint32_t interpolator_mask, uint32_t param_gen_pos,
      reg::RB_DEPTHCONTROL normalized_depth_control,
      uint32_t normalized_color_mask,
      bool apply_polygon_offset_in_shader) const;

  // Ensures the shader's ucode analysis and a Translation for the modification
  // exist, WITHOUT translating to SPIR-V. Returns the (possibly untranslated)
  // Translation.
  Shader::Translation* EnsureGuestTranslation(
      SpirvShader& shader, uint64_t spirv_modification);
  // Shared guest feature/modification settings only; D3D12 never emits SPIR-V.
  std::unique_ptr<SpirvShaderTranslator> CreateTranslator() const override;
  bool precise_interpolation_supported() const;
  bool depth_float24_round() const override {
    return render_target_cache_.depth_float24_round();
  }
  bool depth_float24_convert_in_pixel_shader() const override {
    return render_target_cache_.depth_float24_convert_in_pixel_shader();
  }
  const XeDxilShaderBinary* GetGuestNativeVertexDxil(Shader::Translation& translation);
  const XeDxilShaderBinary* GetGuestNativePixelDxil(Shader::Translation& translation);
  // Finds the pipeline for the state, or asks the creators for it. Nothing is
  // compiled here. |awaited| for one that the draw will wait for.
  // If draw_util::IsRasterizationPotentiallyDone is false, the pixel shader
  // MUST be made nullptr BEFORE calling this!
  bool ConfigurePipeline(
      Shader::Translation* vertex_shader, Shader::Translation* pixel_shader,
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      reg::RB_DEPTHCONTROL normalized_depth_control,
      uint32_t normalized_color_mask, bool apply_polygon_offset_in_shader,
      bool zpd_total, bool viz_survey,
      uint32_t bound_depth_and_color_render_target_bits,
      const uint32_t* bound_depth_and_color_render_targets_formats,
      bool awaited, void** pipeline_handle_out);

  // Null while it is being created, or if that failed.
  static ID3D12PipelineState* GetD3D12PipelineByHandle(const void* handle) {
    return reinterpret_cast<ID3D12PipelineState*>(
        uintptr_t(xe_pipeline_handle_load(
            &reinterpret_cast<const Pipeline*>(handle)->publication)));
  }

 private:
  // Update PipelineDescription::kVersion if any of the Pipeline* enums are
  // changed!

  enum class PipelineStripCutIndex : uint32_t {
    kNone,
    kFFFF,
    kFFFFFFFF,
  };

  enum class PipelineTessellationMode : uint32_t {
    kNone,
    kDiscrete,
    kContinuous,
    kAdaptive,
  };

  enum class PipelinePatchType : uint32_t {
    kNone,
    kLine,
    kTriangle,
    kQuad,
  };

  enum class PipelinePrimitiveTopologyType : uint32_t {
    kPoint,
    kLine,
    kTriangle,
  };

  enum class PipelineGeometryShader : uint32_t {
    kNone,
    kPointList,
    kRectangleList,
    kQuadList,
    // Lines expanded to 1 guest pixel wide for resolution-scaled draws.
    kLineList,
  };

  enum class PipelineCullMode : uint32_t {
    kNone,
    kFront,
    kBack,
    // Special case, handled via disabling the pixel shader and depth / stencil.
    kDisableRasterization,
  };

  enum class PipelineBlendFactor : uint32_t {
    kZero,
    kOne,
    kSrcColor,
    kInvSrcColor,
    kSrcAlpha,
    kInvSrcAlpha,
    kDestColor,
    kInvDestColor,
    kDestAlpha,
    kInvDestAlpha,
    kBlendFactor,
    kInvBlendFactor,
    kSrcAlphaSat,
    kAlphaFactor,
    kInvAlphaFactor,
  };

  // Update PipelineDescription::kVersion if anything is changed!
  XEPACKEDSTRUCT(PipelineRenderTarget, {
    uint32_t used : 1;                          // 1
    xenos::ColorRenderTargetFormat format : 4;  // 5
    PipelineBlendFactor src_blend : 4;          // 9
    PipelineBlendFactor dest_blend : 4;         // 13
    xenos::BlendOp blend_op : 3;                // 16
    PipelineBlendFactor src_blend_alpha : 4;    // 20
    PipelineBlendFactor dest_blend_alpha : 4;   // 24
    xenos::BlendOp blend_op_alpha : 3;          // 27
    uint32_t write_mask : 4;                    // 31
  });

  XEPACKEDSTRUCT(PipelineDescription, {
    uint64_t vertex_shader_hash;
    uint64_t vertex_shader_modification;
    // 0 if drawing without a pixel shader.
    uint64_t pixel_shader_hash;
    uint64_t pixel_shader_modification;

    int32_t depth_bias;
    float depth_bias_slope_scaled;

    PipelineStripCutIndex strip_cut_index : 2;  // 2
    // PipelinePrimitiveTopologyType for a vertex shader.
    // xenos::TessellationMode for a domain shader.
    uint32_t primitive_topology_type_or_tessellation_mode : 2;  // 4
    // Zero for non-kVertex host_vertex_shader_type.
    PipelineGeometryShader geometry_shader : 3;       // 7
    uint32_t fill_mode_wireframe : 1;                 // 8
    PipelineCullMode cull_mode : 2;                   // 10
    uint32_t front_counter_clockwise : 1;             // 11
    uint32_t depth_clip : 1;                          // 12
    xenos::MsaaSamples host_msaa_samples : 2;         // 14
    xenos::DepthRenderTargetFormat depth_format : 1;  // 15
    xenos::CompareFunction depth_func : 3;            // 18
    uint32_t depth_write : 1;                         // 19
    uint32_t stencil_enable : 1;                      // 20
    uint32_t stencil_read_mask : 8;                   // 28
    // Native draw (scale threshold), keeps slope-scale unscaled.
    uint32_t resolution_scale_native : 1;  // 29
    // ROV only - selects the depth-only pixel shader, which is specialized
    // for the guest count. host_msaa_samples can't, guest 2x is rasterized as
    // host 4x there.
    xenos::MsaaSamples guest_msaa_samples : 2;  // 31
    // Selects the counting depth-only pixel shader when there's no guest PS.
    // RTV: hybrid occlusion query draw (shader counting for Total).
    // ROV: VIZ survey draw (occlusion_query_viz), ZPass as a flag.
    // Hybrid queries are RTV only, so the two never meet.
    uint32_t counting_depth_only : 1;  // 32

    uint32_t stencil_write_mask : 8;                   // 8
    xenos::StencilOp stencil_front_fail_op : 3;        // 11
    xenos::StencilOp stencil_front_depth_fail_op : 3;  // 14
    xenos::StencilOp stencil_front_pass_op : 3;        // 17
    xenos::CompareFunction stencil_front_func : 3;     // 20
    xenos::StencilOp stencil_back_fail_op : 3;         // 23
    xenos::StencilOp stencil_back_depth_fail_op : 3;   // 26
    xenos::StencilOp stencil_back_pass_op : 3;         // 29
    xenos::CompareFunction stencil_back_func : 3;      // 32

    PipelineRenderTarget render_targets[xenos::kMaxColorRenderTargets];

    inline bool operator==(const PipelineDescription& other) const;
    // Bumped to invalidate caches: vertex/pixel_shader_modification are now
    // the shared guest modification encoding; then
    // again for the constant-alpha blend state; then again for
    // guest_msaa_samples changing the bitfield layout; then again for
    // zpd_total; then again for it also covering VIZ surveys; then again for
    // dropping use_native_dxil; then again for the line geometry shader
    // widening geometry_shader.
    static constexpr uint32_t kVersion = 0x20261108;
  });

  XEPACKEDSTRUCT(PipelineStoredDescription, {
    uint64_t description_hash;
    PipelineDescription description;
  });

  struct PipelineRuntimeDescription {
    ID3D12RootSignature* root_signature;
    Shader::Translation* vertex_shader;
    Shader::Translation* pixel_shader;
    // Native guest bytecode, using the shared root signature.
    // Caches retain stable owned entries. Default initialization also covers
    // storage reloads, before workers compile the guest shaders.
    // Guest vertex or domain bytecode, selected by the host shader type.
    const XeDxilShaderBinary* native_vertex_dxil = nullptr;
    const XeDxilShaderBinary* native_pixel_dxil = nullptr;
    D3D12_SHADER_BYTECODE native_tess_host_vs = {};
    D3D12_SHADER_BYTECODE native_tess_host_hs = {};
    // What a creator builds the native stages of, from the ucode. Point into a
    // SpirvShader's Translation in shaders_ (never erased).
    Shader::Translation* native_vertex_translation = nullptr;
    Shader::Translation* native_pixel_translation = nullptr;
    // Native DXIL for the built-in geometry shader (primitive expansion). When
    // set, the pipeline binds it as the geometry shader. Points into
    // native_geometry_dxil_cache_ (released after creators and pipelines retire).
    const XeDxilShaderBinary* native_geometry_dxil = nullptr;
    PipelineDescription description;
  };

  union GeometryShaderKey {
    uint32_t key;
    struct {
      PipelineGeometryShader type : 3;
      uint32_t interpolator_count : 5;
      uint32_t user_clip_plane_count : 3;
      uint32_t user_clip_plane_cull : 1;
      uint32_t has_vertex_kill_and : 1;
      uint32_t has_point_size : 1;
      uint32_t has_point_coordinates : 1;
    };

    GeometryShaderKey() : key(0) { static_assert_size(*this, sizeof(key)); }

    bool operator==(const GeometryShaderKey& other_key) const {
      return key == other_key.key;
    }
    bool operator!=(const GeometryShaderKey& other_key) const {
      return !(*this == other_key);
    }
  };

  SpirvShader* LoadShader(xenos::ShaderType shader_type,
                          const uint32_t* host_address, uint32_t dword_count,
                          uint64_t data_hash);

  // Analyze guest instructions before parallel native shader generation.
  void AnalyzeShadersForStorage(const StoredTranslations& translations_needed);

  // Build native stages and the fixed root signature for storage warm-up.
  bool BuildNativePipelineDxil(Shader::Translation* vertex_translation,
                             Shader::Translation* pixel_translation,
                             PipelineRuntimeDescription& runtime_description);

  // If draw_util::IsRasterizationPotentiallyDone is false, the pixel shader
  // MUST be made nullptr BEFORE calling this. Shaders need not be translated
  // yet, only their hash and modification are used. The root signature uses the
  // VS bindings and is updated after background translation.
  bool GetCurrentStateDescription(
      Shader::Translation* vertex_shader, Shader::Translation* pixel_shader,
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      reg::RB_DEPTHCONTROL normalized_depth_control,
      uint32_t normalized_color_mask, bool depth_bias_in_pixel_shader,
      bool zpd_total, bool viz_survey,
      uint32_t bound_depth_and_color_render_target_bits,
      const uint32_t* bound_depth_and_color_render_target_formats,
      PipelineRuntimeDescription& runtime_description_out);

  // Modifications are raw SpirvShaderTranslator::Modification values (uint64_t
  // to avoid pulling spirv_shader_translator.h into this header).
  static bool GetGeometryShaderKey(PipelineGeometryShader geometry_shader_type,
                                   uint64_t vertex_shader_modification,
                                   uint64_t pixel_shader_modification,
                                   GeometryShaderKey& key_out);

  // Generates and caches native primitive-expansion DXIL directly.
  // Keyed by GeometryShaderKey. Returns nullptr on failure. Thread safe.
  const XeDxilShaderBinary* GetGuestNativeGeometryDxil(GeometryShaderKey key);

  ID3D12PipelineState* CreateD3D12Pipeline(
      const PipelineRuntimeDescription& runtime_description);

  D3D12CommandProcessor& command_processor_;
  const RegisterFile& register_file_;
  const D3D12RenderTargetCache& render_target_cache_;
  bool zpd_hybrid_supported_;

  // Temporary storage for AnalyzeUcode calls on the processor thread.
  StringBuffer ucode_disasm_buffer_;

  // Shared guest analysis settings and modification derivation; no IR conversion.
  GuestSpirvShaderCache guest_shader_cache_;
  // For threads that need a translation another one builds.
  retro_eventcount_t native_settled_ = {};
  bool native_settled_ready_ = false;
  using OwnedNativeDxil = std::unique_ptr<XeDxilShaderBinary,
                                        void (*)(XeDxilShaderBinary*)>;
  // Successful binaries and completed failures are immutable until joined clear.
  xe_ready_cache native_geometry_dxil_cache_{};
  static void* CreateNativeGeometryDxil(void*, uint64_t key) noexcept;
  static void DestroyNativeGeometryDxil(void* binary) noexcept;
  // Native ROV depth-only shaders, with the linkage of the guest stages.
  XeDxilShaderBinary native_rov_depth_pixel_shaders_[3][2] = {};

  // Ucode hash -> shader.
  xe::KeyTable<uint64_t, SpirvShader*> shaders_;

  // Host-depth helpers indexed by conversion mode and coverage counting.
  // Containers are owned directly, without a second bytecode allocation.
  XeDxilShaderBinary native_depth_only_pixel_shaders_[3][2] = {};

  friend struct PipelinePublicationTest;
  struct Pipeline {
    xe_pipeline_publication publication{};
    Pipeline() { xe_pipeline_publication_init(&publication); }
    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;
    PipelineRuntimeDescription description;
    // Built speculatively by the storage warm-up, not by a draw. Cleared on
    // rebuild, which is what limits it to one attempt. A live pipeline that
    // fails is a real failure and is never retried.
    bool from_storage{false};
    // Whether the next draw should rebuild this entry from live state.
    bool wants_rebuild() const {
      return from_storage && xe_pipeline_flag_load(&publication, XE_PIPELINE_FAILED);
    }
  };

  static int CreationCost(const PipelineRuntimeDescription& description);
  // One that is still in line behind others that can wait longer is asked for
  // once more, ahead of them.
  void PromotePipeline(Pipeline* pipeline, int who);

  // All previously generated pipelines by their descriptions. Only the command
  // thread looks one up or adds one. The creation threads use the entries they
  // are given, which stay where they are.
  xe::KeyTable<PipelineDescription, Pipeline> pipelines_;

  // Previously used pipeline. This matches our current state settings and
  // allows us to quickly(ish) reuse the pipeline if no registers have been
  // changed.
  Pipeline* current_pipeline_ = nullptr;

  // Currently open shader storage state.
  uint32_t shader_storage_title_id_ = 0;

  // Storage writer for shaders and pipelines (owns file handles and storage
  // index).
  ShaderStorageWriter<PipelineStoredDescription> storage_writer_;

  // Builds one queued pipeline, on a creation thread or on the processor thread
  // draining the warm-up queue. Null if it failed.
  ID3D12PipelineState* CreateQueuedPipeline(
      Pipeline* pipeline);
  // Swaps a created pipeline (or a failure, |state| null) into its entry.
  void StoreCreatedPipeline(Pipeline* pipeline, ID3D12PipelineState* state);
  PipelineCreationQueue<Pipeline*, ID3D12PipelineState*, uint8_t>
      creation_queue_;

};
inline bool PipelineCache::PipelineDescription::operator==(
    const PipelineDescription& other) const {
  constexpr size_t cmp_size = sizeof(PipelineDescription);
#if XE_ARCH_AMD64 == 1
  if constexpr (cmp_size == 64) {
    if (vertex_shader_hash != other.vertex_shader_hash ||
        vertex_shader_modification != other.vertex_shader_modification) {
      return false;
    }
    const __m128i* thiz = (const __m128i*)this;
    const __m128i* thoze = (const __m128i*)&other;
    __m128i cmp32 =
        _mm_cmpeq_epi8(_mm_loadu_si128(thiz + 1), _mm_loadu_si128(thoze + 1));

    cmp32 = _mm_and_si128(cmp32, _mm_cmpeq_epi8(_mm_loadu_si128(thiz + 2),
                                                _mm_loadu_si128(thoze + 2)));

    cmp32 = _mm_and_si128(cmp32, _mm_cmpeq_epi8(_mm_loadu_si128(thiz + 3),
                                                _mm_loadu_si128(thoze + 3)));

    return _mm_movemask_epi8(cmp32) == 0xFFFF;

  } else
#endif
  {
    return !memcmp(this, &other, cmp_size);
  }
}
}  // namespace d3d12
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_D3D12_PIPELINE_CACHE_H_
