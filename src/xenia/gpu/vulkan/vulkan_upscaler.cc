#include "xenia/gpu/vulkan/vulkan_upscaler.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "xenia/base/logging.h"
#include "xenia/gpu/vulkan/vulkan_command_processor.h"
#include "xenia/gpu/xenos.h"
#include "xenia/ui/graphics_util.h"
#include "xenia/ui/vulkan/vulkan_util.h"

namespace xe {
namespace gpu {
namespace vulkan {

// Checked-in SPIR-V of shaders/upscaler_capture.cs.glsl.
namespace shaders {
#include "xenia/gpu/shaders/bytecode/vulkan_spirv/upscaler_capture_cs.h"
#include "xenia/gpu/shaders/bytecode/vulkan_spirv/upscaler_capture_ms_cs.h"
}  // namespace shaders

static_assert(sizeof(xe_upscaler_capture) == 128,
              "The capture shader's push constants are 128 bytes");

VulkanUpscaler::VulkanUpscaler(VulkanCommandProcessor& command_processor,
                               const RegisterFile& register_file,
                               const Memory& memory)
    : command_processor_(command_processor),
      register_file_(register_file),
      memory_(memory),
      interpreter_(register_file, memory) {}

VulkanUpscaler::~VulkanUpscaler() { Shutdown(); }

bool VulkanUpscaler::Initialize(VulkanRenderTargetCache& render_target_cache) {
  Shutdown();
  render_target_cache_ = &render_target_cache;
  const ui::vulkan::VulkanDevice* const vulkan_device =
      command_processor_.GetVulkanDevice();
  // The scene's depth is read from a host render target, and the motion
  // vectors are a two-channel float storage image.
  if (render_target_cache.GetPath() !=
          RenderTargetCache::Path::kHostRenderTargets ||
      !vulkan_device->properties().shaderStorageImageExtendedFormats) {
    return false;
  }
  const ui::vulkan::VulkanDevice::Functions& dfn = vulkan_device->functions();
  const VkDevice device = vulkan_device->device();

  tracker_ = xe_upscaler_tracker_new();
  if (!tracker_) {
    return false;
  }

  VkDescriptorSetLayoutBinding output_bindings[2] = {};
  for (uint32_t i = 0; i < 2; ++i) {
    output_bindings[i].binding = i;
    output_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    output_bindings[i].descriptorCount = 1;
    output_bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo output_layout_info = {
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  output_layout_info.bindingCount = 2;
  output_layout_info.pBindings = output_bindings;
  if (dfn.vkCreateDescriptorSetLayout(device, &output_layout_info, nullptr,
                                      &output_set_layout_) != VK_SUCCESS) {
    Shutdown();
    return false;
  }
  VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                    2 * kMaxFramesInFlight};
  VkDescriptorPoolCreateInfo pool_info = {
      VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = kMaxFramesInFlight;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &pool_size;
  if (dfn.vkCreateDescriptorPool(device, &pool_info, nullptr,
                                 &output_set_pool_) != VK_SUCCESS) {
    Shutdown();
    return false;
  }
  VkDescriptorSetAllocateInfo set_info = {
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  set_info.descriptorPool = output_set_pool_;
  set_info.descriptorSetCount = 1;
  set_info.pSetLayouts = &output_set_layout_;
  for (VkDescriptorSet& output_set : output_sets_) {
    if (dfn.vkAllocateDescriptorSets(device, &set_info, &output_set) !=
        VK_SUCCESS) {
      Shutdown();
      return false;
    }
  }

  const VkDescriptorSetLayout set_layouts[2] = {
      render_target_cache.upscaler_depth_source_layout(), output_set_layout_};
  VkPushConstantRange push_constant_range = {
      VK_SHADER_STAGE_COMPUTE_BIT, 0, uint32_t(sizeof(xe_upscaler_capture))};
  VkPipelineLayoutCreateInfo pipeline_layout_info = {
      VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 2;
  pipeline_layout_info.pSetLayouts = set_layouts;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push_constant_range;
  if (dfn.vkCreatePipelineLayout(device, &pipeline_layout_info, nullptr,
                                 &pipeline_layout_) != VK_SUCCESS) {
    Shutdown();
    return false;
  }
  pipeline_ = ui::vulkan::util::CreateComputePipeline(
      vulkan_device, pipeline_layout_, shaders::upscaler_capture_cs,
      sizeof(shaders::upscaler_capture_cs));
  pipeline_multisampled_ = ui::vulkan::util::CreateComputePipeline(
      vulkan_device, pipeline_layout_, shaders::upscaler_capture_ms_cs,
      sizeof(shaders::upscaler_capture_ms_cs));
  if (pipeline_ == VK_NULL_HANDLE ||
      pipeline_multisampled_ == VK_NULL_HANDLE) {
    XELOGE("VulkanUpscaler: failed to create the capture pipelines");
    Shutdown();
    return false;
  }
  ready_ = true;
  return true;
}

void VulkanUpscaler::Shutdown() {
  ready_ = false;
  active_ = false;
  if (render_target_cache_) {
    const ui::vulkan::VulkanDevice* const vulkan_device =
        command_processor_.GetVulkanDevice();
    const ui::vulkan::VulkanDevice::Functions& dfn =
        vulkan_device->functions();
    const VkDevice device = vulkan_device->device();
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyPipeline, device,
                                           pipeline_multisampled_);
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyPipeline, device,
                                           pipeline_);
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyPipelineLayout, device,
                                           pipeline_layout_);
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyDescriptorPool, device,
                                           output_set_pool_);
    ui::vulkan::util::DestroyAndNullHandle(dfn.vkDestroyDescriptorSetLayout,
                                           device, output_set_layout_);
    render_target_cache_ = nullptr;
  }
  for (VkDescriptorSet& output_set : output_sets_) {
    output_set = VK_NULL_HANDLE;
  }
  xe_upscaler_tracker_free(tracker_);
  tracker_ = nullptr;
}

void VulkanUpscaler::PositionSink::Export(
    ucode::ExportRegister export_register, const float* value,
    uint32_t value_mask) {
  if (export_register == ucode::ExportRegister::kVSPosition) {
    for (uint32_t i = 0; i < 4; ++i) {
      if (value_mask & (UINT32_C(1) << i)) {
        position_[i] = value[i];
      }
    }
    written_ |= value_mask & 0b1111;
  } else if (export_register ==
             ucode::ExportRegister::kVSPointSizeEdgeFlagKillVertex) {
    if ((value_mask & 0b0100) &&
        (xe::memory::Reinterpret<uint32_t>(value[2]) & ~(UINT32_C(1) << 31))) {
      killed_ = true;
    }
  }
}

bool VulkanUpscaler::TakeProbes(const Shader& vertex_shader,
                                const draw_util::ViewportInfo& viewport_info,
                                float* probes) {
  if (!ShaderInterpreter::CanInterpretShader(vertex_shader) ||
      vertex_shader.memexport_eM_written()) {
    return false;
  }
  const RegisterFile& regs = register_file_;
  auto vgt_draw_initiator = regs.Get<reg::VGT_DRAW_INITIATOR>();
  const uint32_t index_count = vgt_draw_initiator.num_indices;
  if (!index_count) {
    return false;
  }
  const bool indexed =
      vgt_draw_initiator.source_select == xenos::SourceSelect::kDMA;
  if (!indexed &&
      vgt_draw_initiator.source_select != xenos::SourceSelect::kAutoIndex) {
    return false;
  }
  // The indices as the primitive processor and the draw extent estimator
  // read them.
  auto vgt_dma_size = regs.Get<reg::VGT_DMA_SIZE>();
  const uint8_t* index_buffer = nullptr;
  xenos::Endian index_endian = vgt_dma_size.swap_mode;
  const bool index_16 =
      vgt_draw_initiator.index_size == xenos::IndexFormat::kInt16;
  if (indexed) {
    uint32_t index_buffer_base = xenos::CpuToGpu(regs[XE_GPU_REG_VGT_DMA_BASE]);
    if (index_16) {
      if (index_endian == xenos::Endian::k8in32) {
        index_endian = xenos::Endian::k8in16;
      } else if (index_endian == xenos::Endian::k16in32) {
        index_endian = xenos::Endian::kNone;
      }
      index_buffer_base &= ~uint32_t(sizeof(uint16_t) - 1);
    } else {
      index_buffer_base &= ~uint32_t(sizeof(uint32_t) - 1);
    }
    index_buffer = memory_.TranslatePhysical<const uint8_t*>(index_buffer_base);
    if (!index_buffer) {
      return false;
    }
  }
  const uint32_t index_offset = regs.Get<reg::VGT_INDX_OFFSET>().indx_offset;
  const uint32_t min_index = regs.Get<reg::VGT_MIN_VTX_INDX>().min_indx;
  const uint32_t max_index = regs.Get<reg::VGT_MAX_VTX_INDX>().max_indx;
  const uint32_t reset_index =
      regs.Get<reg::VGT_MULTI_PRIM_IB_RESET_INDX>().reset_indx;
  const bool reset_enabled =
      regs.Get<reg::PA_SU_SC_MODE_CNTL>().multi_prim_ib_ena;

  xe_upscaler_viewport viewport;
  for (uint32_t i = 0; i < 3; ++i) {
    viewport.ndc_scale[i] = viewport_info.ndc_scale[i];
    viewport.ndc_offset[i] = viewport_info.ndc_offset[i];
  }
  viewport.x = float(viewport_info.xy_offset[0]);
  viewport.y = float(viewport_info.xy_offset[1]);
  viewport.width = float(viewport_info.xy_extent[0]);
  viewport.height = float(viewport_info.xy_extent[1]);
  viewport.z_min = viewport_info.z_min;
  viewport.z_max = viewport_info.z_max;

  interpreter_.SetShader(vertex_shader);
  interpreter_.SetExportSink(&position_sink_);
  bool taken = true;
  for (uint32_t probe = 0; probe < XE_UPSCALER_PROBES; ++probe) {
    // The same places of the draw every frame, spread over it.
    const uint32_t position = uint32_t(
        uint64_t(index_count - 1) * probe / (XE_UPSCALER_PROBES - 1));
    uint32_t vertex_index = position;
    if (indexed) {
      if (position >= vgt_dma_size.num_words) {
        taken = false;
        break;
      }
      if (index_16) {
        uint16_t index;
        std::memcpy(&index, index_buffer + size_t(position) * 2, 2);
        vertex_index = index;
      } else {
        std::memcpy(&vertex_index, index_buffer + size_t(position) * 4, 4);
      }
      vertex_index = xenos::GpuSwap(vertex_index, index_endian) & 0xFFFFFF;
      if (reset_enabled && vertex_index == reset_index) {
        taken = false;
        break;
      }
    }
    vertex_index = std::min(
        max_index, std::max(min_index, (vertex_index + index_offset) & 0xFFFFFF));
    position_sink_.Reset();
    interpreter_.temp_registers()[0] = float(vertex_index);
    interpreter_.Execute();
    if (!position_sink_.complete()) {
      taken = false;
      break;
    }
    xe_upscaler_probe(&viewport, position_sink_.position(),
                      probes + probe * 4);
  }
  interpreter_.SetExportSink(nullptr);
  return taken;
}

void VulkanUpscaler::ClosePass() {
  pass_draws_ = 0;
  pass_depth_greater_ = 0;
  pass_depth_less_ = 0;
  pass_depth_key_ = 0;
}

void VulkanUpscaler::DrawActive(
    const Shader& vertex_shader, const Shader* pixel_shader,
    reg::RB_DEPTHCONTROL normalized_depth_control, bool primitive_polygonal,
    const PrimitiveProcessor::ProcessingResult& primitive_result,
    uint32_t draw_scale_x, uint32_t draw_scale_y,
    draw_util::ViewportInfo& viewport_info) {
  // The scene: depth-tested triangles in clip space, through a viewport of
  // a good part of the picture that is not a square (a shadow map's).
  if (!normalized_depth_control.z_enable || !primitive_polygonal ||
      primitive_result.host_vertex_shader_type !=
          Shader::HostVertexShaderType::kVertex) {
    return;
  }
  auto pa_cl_vte_cntl = register_file_.Get<reg::PA_CL_VTE_CNTL>();
  if (pa_cl_vte_cntl.vtx_xy_fmt || pa_cl_vte_cntl.vtx_z_fmt ||
      !pa_cl_vte_cntl.vtx_w0_fmt || !pa_cl_vte_cntl.vport_x_scale_ena ||
      !pa_cl_vte_cntl.vport_y_scale_ena) {
    return;
  }
  // A quad or a single triangle is a pass of the title's own over the
  // picture (lighting, fog) that reads what the scene left pixel for pixel:
  // it stays where it is.
  const uint32_t index_count =
      register_file_.Get<reg::VGT_DRAW_INITIATOR>().num_indices;
  if (index_count <= 6) {
    return;
  }
  const uint32_t extent_x = viewport_info.xy_extent[0];
  const uint32_t extent_y = viewport_info.xy_extent[1];
  if (!extent_x || !extent_y || extent_x == extent_y || !draw_scale_x ||
      !draw_scale_y) {
    return;
  }
  const uint32_t global_scale_x = render_target_cache_->draw_resolution_scale_x();
  const uint32_t global_scale_y = render_target_cache_->draw_resolution_scale_y();
  if (uint64_t(extent_x / draw_scale_x) * (extent_y / draw_scale_y) * 4 <
      uint64_t(output_width_ / global_scale_x) *
          (output_height_ / global_scale_y)) {
    return;
  }
  const uint32_t depth_key =
      render_target_cache_->last_update_depth_render_target_key();
  if (!depth_key) {
    return;
  }
  if (pass_draws_ && depth_key != pass_depth_key_) {
    // Another depth buffer with the one before never resolved: its draws
    // are of no picture.
    double unused_map[16];
    xe_upscaler_tracker_solve(tracker_, 1.0, unused_map, nullptr, nullptr);
    ClosePass();
  }
  pass_depth_key_ = depth_key;
  ++pass_draws_;
  switch (normalized_depth_control.zfunc) {
    case xenos::CompareFunction::kGreater:
    case xenos::CompareFunction::kGreaterEqual:
      ++pass_depth_greater_;
      break;
    case xenos::CompareFunction::kLess:
    case xenos::CompareFunction::kLessEqual:
      ++pass_depth_less_;
      break;
    default:
      break;
  }

  // Probes are where the vertices land without the jitter.
  float* probes = xe_upscaler_tracker_draw(
      tracker_, xe_upscaler_signature(
                    vertex_shader.ucode_data_hash(),
                    pixel_shader ? pixel_shader->ucode_data_hash() : 0,
                    index_count,
                    uint32_t(primitive_result.guest_primitive_type)));
  if (probes && !TakeProbes(vertex_shader, viewport_info, probes)) {
    xe_upscaler_tracker_drop(tracker_);
  }

  // The jitter is in output pixels; this render target's pixel takes
  // stretch of them.
  pass_jitter_x_ = jitter_x_ / stretch_x_;
  pass_jitter_y_ = jitter_y_ / stretch_y_;
  viewport_info.ndc_offset[0] += 2.0f * pass_jitter_x_ / float(extent_x);
  viewport_info.ndc_offset[1] += 2.0f * pass_jitter_y_ / float(extent_y);
}

void VulkanUpscaler::ResolveActive(ui::Presenter* presenter) {
  const bool inverted = pass_depth_greater_ > pass_depth_less_;
  const uint32_t depth_key = pass_depth_key_;
  ClosePass();

  // The pass ends here whether or not it is captured.
  double map[16];
  const unsigned solved =
      xe_upscaler_tracker_solve(
          tracker_,
          0.25 * double(std::max(
                     render_target_cache_->draw_resolution_scale_x(),
                     render_target_cache_->draw_resolution_scale_y())),
          map, nullptr, nullptr);

  // The rectangle resolved, as draw_util::GetResolveInfo reads it: on the
  // screen, the window offset then placing it on the render target.
  const RegisterFile& regs = register_file_;
  xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(0);
  if (fetch.type != xenos::FetchConstantType::kVertex || fetch.size != 3 * 2) {
    return;
  }
  const float* vertices_guest = memory_.TranslatePhysical<const float*>(
      fetch.address * sizeof(uint32_t));
  if (!vertices_guest) {
    return;
  }
  const float half_pixel_offset =
      regs.Get<reg::PA_SU_VTX_CNTL>().pix_center == xenos::PixelCenter::kD3DZero
          ? 0.5f
          : 0.0f;
  int32_t vertices_fixed[6];
  for (size_t i = 0; i < 6; ++i) {
    vertices_fixed[i] = ui::FloatToD3D11Fixed16p8(
        xenos::GpuSwap(vertices_guest[i], fetch.endian) + half_pixel_offset);
  }
  xe_upscaler_resolve resolve = {};
  resolve.x0 = (std::min({vertices_fixed[0], vertices_fixed[2],
                          vertices_fixed[4]}) + 127) >> 8;
  resolve.y0 = (std::min({vertices_fixed[1], vertices_fixed[3],
                          vertices_fixed[5]}) + 127) >> 8;
  resolve.x1 = (std::max({vertices_fixed[0], vertices_fixed[2],
                          vertices_fixed[4]}) + 127) >> 8;
  resolve.y1 = (std::max({vertices_fixed[1], vertices_fixed[3],
                          vertices_fixed[5]}) + 127) >> 8;
  if (regs.Get<reg::PA_SU_SC_MODE_CNTL>().vtx_window_offset_enable) {
    auto pa_sc_window_offset = regs.Get<reg::PA_SC_WINDOW_OFFSET>();
    resolve.window_x = pa_sc_window_offset.window_x_offset;
    resolve.window_y = pa_sc_window_offset.window_y_offset;
  }
  // Nothing is left of or above the render target's origin.
  resolve.x0 = std::max(resolve.x0, -resolve.window_x);
  resolve.y0 = std::max(resolve.y0, -resolve.window_y);
  if (resolve.x0 < 0 || resolve.y0 < 0 || resolve.x1 <= resolve.x0 ||
      resolve.y1 <= resolve.y0) {
    return;
  }
  // The whole picture: the rectangle itself when it starts at the origin,
  // else (one of several tiles) the texture resolved into.
  if (!resolve.x0 && !resolve.y0 && !resolve.window_x && !resolve.window_y) {
    resolve.picture_width = uint32_t(resolve.x1);
    resolve.picture_height = uint32_t(resolve.y1);
  } else {
    auto rb_copy_dest_pitch = regs.Get<reg::RB_COPY_DEST_PITCH>();
    resolve.picture_width =
        std::max(uint32_t(rb_copy_dest_pitch.copy_dest_pitch),
                 uint32_t(resolve.x1));
    resolve.picture_height =
        std::max(uint32_t(rb_copy_dest_pitch.copy_dest_height),
                 uint32_t(resolve.y1));
  }
  // The scene is a picture about the size of the one shown, not larger and
  // not a square: neither a shadow map nor a small reflection. Of several
  // the nearest in size is kept.
  const float native_width =
      float(output_width_) /
      float(render_target_cache_->draw_resolution_scale_x());
  const float native_height =
      float(output_height_) /
      float(render_target_cache_->draw_resolution_scale_y());
  if (resolve.picture_width == resolve.picture_height ||
      float(resolve.picture_width) > native_width + 8.0f ||
      float(resolve.picture_height) > native_height + 8.0f ||
      float(resolve.picture_width) * float(resolve.picture_height) * 4.0f <
          native_width * native_height) {
    return;
  }
  const float score =
      std::fabs(std::log(float(resolve.picture_width) / native_width)) +
      std::fabs(std::log(float(resolve.picture_height) / native_height));
  if (frame_captured_ && score > frame_score_ + 0.001f) {
    return;
  }

  ui::vulkan::VulkanPresenter::GuestOutputUpscalerImages images;
  if (!presenter ||
      !static_cast<ui::vulkan::VulkanPresenter*>(presenter)
           ->AcquireWritableGuestOutputUpscalerImages(output_width_,
                                                      output_height_, images)) {
    return;
  }
  uint32_t source_width, source_height, scale_x, scale_y;
  bool multisampled;
  VkDescriptorSet source_set;
  if (!render_target_cache_->UseDepthAsUpscalerSource(
          depth_key, source_set, source_width, source_height, scale_x, scale_y,
          multisampled)) {
    return;
  }
  const ui::vulkan::VulkanDevice* const vulkan_device =
      command_processor_.GetVulkanDevice();
  const VkDescriptorSet output_set = output_sets_[uint32_t(
      command_processor_.GetCurrentFrame() % kMaxFramesInFlight)];
  bool fill = !frame_captured_ || score < frame_score_ - 0.001f;
  if (frame_images_version_ != images.version) {
    // The frame's first write of these images.
    frame_images_version_ = images.version;
    frame_captured_ = false;
    fill = true;
    VkDescriptorImageInfo image_infos[2] = {};
    image_infos[0].imageView = images.motion_view;
    image_infos[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    image_infos[1].imageView = images.depth_view;
    image_infos[1].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkWriteDescriptorSet writes[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
      writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[i].dstSet = output_set;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      writes[i].pImageInfo = &image_infos[i];
    }
    vulkan_device->functions().vkUpdateDescriptorSets(vulkan_device->device(),
                                                      2, writes, 0, nullptr);
    // Whatever read them last (the copy to the frontend's frame, three
    // pictures ago) is done with them; all of both is written anew.
    for (VkImage image : {images.motion, images.depth}) {
      command_processor_.PushImageMemoryBarrier(
          image, ui::vulkan::util::InitializeSubresourceRange(),
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
          VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
          VK_IMAGE_LAYOUT_GENERAL);
    }
  }

  resolve.scale_x = scale_x;
  resolve.scale_y = scale_y;
  resolve.source_width = source_width;
  resolve.source_height = source_height;
  resolve.output_width = output_width_;
  resolve.output_height = output_height_;
  xe_upscaler_capture capture;
  float stretch_x, stretch_y;
  if (!xe_upscaler_capture_setup(&capture, &resolve, map, pass_jitter_x_,
                                 pass_jitter_y_,
                                 fill ? XE_UPSCALER_CAPTURE_FILL : 0,
                                 inverted ? 0.0f : 1.0f, &stretch_x,
                                 &stretch_y)) {
    // (the barriers pushed above stand: the images are in GENERAL either
    // way, and nothing of the frame is in them)
    command_processor_.SubmitBarriers(true);
    return;
  }

  command_processor_.SubmitBarriers(true);
  command_processor_.BindExternalComputePipeline(
      multisampled ? pipeline_multisampled_ : pipeline_);
  DeferredCommandBuffer& command_buffer =
      command_processor_.deferred_command_buffer();
  const VkDescriptorSet sets[2] = {source_set, output_set};
  command_buffer.CmdVkBindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE,
                                         pipeline_layout_, 0, 2, sets, 0,
                                         nullptr);
  command_buffer.CmdVkPushConstants(pipeline_layout_,
                                    VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                    sizeof(capture), &capture);
  const uint32_t dispatch_width =
      fill ? output_width_ : uint32_t(capture.rect[2] - capture.rect[0]);
  const uint32_t dispatch_height =
      fill ? output_height_ : uint32_t(capture.rect[3] - capture.rect[1]);
  command_buffer.CmdVkDispatch((dispatch_width + 7) / 8,
                               (dispatch_height + 7) / 8, 1);

  frame_captured_ = true;
  frame_score_ = score;
  frame_solved_ = (solved & XE_UPSCALER_SOLVED) != 0;
  frame_inverted_ = inverted;
  next_stretch_x_ = stretch_x;
  next_stretch_y_ = stretch_y;
  frame_jitter_x_ = pass_jitter_x_ * stretch_x;
  frame_jitter_y_ = pass_jitter_y_ * stretch_y;
}

void VulkanUpscaler::OnSwap(ui::vulkan::VulkanPresenter& presenter,
                            uint64_t image_version, uint32_t width,
                            uint32_t height) {
  xe_upscaler_frame frame = {};
  frame.serial = ++serial_;
  const bool valid = active_ && frame_captured_ &&
                     frame_images_version_ == image_version &&
                     width == output_width_ && height == output_height_;
  if (valid) {
    frame.flags = XE_UPSCALER_FRAME_VALID;
    // A picture that follows one without motion, or whose own motion is
    // not known, follows nothing.
    if (!frame_solved_ || !previous_frame_valid_) {
      frame.flags |= XE_UPSCALER_FRAME_RESET;
    }
    if (frame_inverted_) {
      frame.flags |= XE_UPSCALER_FRAME_INVERTED;
    }
    frame.jitter_x = frame_jitter_x_;
    frame.jitter_y = frame_jitter_y_;
  }
  presenter.SetWritableGuestOutputUpscalerFrame(frame);
  previous_frame_valid_ = valid;

  // The next frame.
  const unsigned control = ready_ ? xe_upscaler_control_load() : 0;
  const bool wanted = (control & XE_UPSCALER_WANTED) != 0;
  const bool restart =
      wanted != active_ || width != output_width_ || height != output_height_;
  active_ = wanted;
  output_width_ = width;
  output_height_ = height;
  // (one jitter for all of a frame's draws: the stretch a capture finds is
  // the next frame's)
  stretch_x_ = next_stretch_x_;
  stretch_y_ = next_stretch_y_;
  if (restart) {
    stretch_x_ = stretch_y_ = next_stretch_x_ = next_stretch_y_ = 1.0f;
    jitter_index_ = 0;
    previous_frame_valid_ = false;
  }
  if (active_ || restart) {
    xe_upscaler_tracker_next_frame(tracker_, restart);
  }
  if (active_) {
    xe_upscaler_jitter(jitter_index_++, control & XE_UPSCALER_PHASE_MASK,
                       &jitter_x_, &jitter_y_);
  } else {
    jitter_x_ = jitter_y_ = 0.0f;
  }
  ClosePass();
  frame_captured_ = false;
  frame_solved_ = false;
  frame_images_version_ = UINT64_MAX;
}

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe
