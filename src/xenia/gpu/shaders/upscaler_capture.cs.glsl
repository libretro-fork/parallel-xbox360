// The frontend temporal upscaler's capture pass (libretro/core_upscaler.h):
// the scene's depth as its render target has it, and each pixel's motion
// from where its surface was the frame before, through the camera's map.
// Built twice: plain, and with XE_UPSCALER_MSAA for a multisampled target
// (upscaler_capture_ms_cs.spv), whose first sample is read.
//   glslangValidator -V --target-env vulkan1.0 -S comp [-DXE_UPSCALER_MSAA]
#version 450
#extension GL_EXT_samplerless_texture_functions : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(push_constant) uniform XeUpscalerCapture {
  mat4 map;
  vec2 source_scale;
  vec2 source_offset;
  vec2 motion_scale;
  vec2 jitter;
  ivec4 rect;
  ivec2 source_max;
  uint flags;
  float far_depth;
} xe_capture;

#ifdef XE_UPSCALER_MSAA
layout(set = 0, binding = 0) uniform texture2DMS xe_source_depth;
#else
layout(set = 0, binding = 0) uniform texture2D xe_source_depth;
#endif
layout(set = 1, binding = 0, rg16f) uniform writeonly image2D xe_motion;
layout(set = 1, binding = 1, r32f) uniform writeonly image2D xe_depth;

void main() {
  bool fill = (xe_capture.flags & 1u) != 0u;
  ivec2 pixel = ivec2(gl_GlobalInvocationID.xy) +
                (fill ? ivec2(0) : xe_capture.rect.xy);
  if (any(greaterThanEqual(pixel, imageSize(xe_motion)))) {
    return;
  }
  if (any(lessThan(pixel, xe_capture.rect.xy)) ||
      any(greaterThanEqual(pixel, xe_capture.rect.zw))) {
    if (fill) {
      imageStore(xe_motion, pixel, vec4(0.0));
      imageStore(xe_depth, pixel, vec4(xe_capture.far_depth));
    }
    return;
  }
  vec2 source = (vec2(pixel) + 0.5) * xe_capture.source_scale +
                xe_capture.source_offset;
  ivec2 texel = clamp(ivec2(floor(source)), ivec2(0), xe_capture.source_max);
  float depth = texelFetch(xe_source_depth, texel, 0).r;
  // The frame was drawn moved by the jitter: the surface seen here is at
  // this place less the jitter, and so was it the frame before.
  vec2 place = source - xe_capture.jitter;
  vec4 then = xe_capture.map * vec4(place, depth, 1.0);
  vec2 motion = vec2(0.0);
  if (then.w > 0.0) {
    motion = (then.xy / then.w - place) * xe_capture.motion_scale;
  }
  imageStore(xe_motion, pixel, vec4(motion, 0.0, 0.0));
  imageStore(xe_depth, pixel, vec4(depth));
}
