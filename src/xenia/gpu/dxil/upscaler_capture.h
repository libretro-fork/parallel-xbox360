/* Native DXIL of the frontend temporal upscaler's capture pass
 * (libretro/core_upscaler.h). MSVC C89. */
#ifndef XE_GPU_DXIL_UPSCALER_CAPTURE_H
#define XE_GPU_DXIL_UPSCALER_CAPTURE_H
#include "shader_module.h"
#ifdef __cplusplus
extern "C" {
#endif
/* An 8x8x1 compute shader, the same pass as shaders/upscaler_capture.cs.glsl:
 * b0 is the 128 bytes of xe_upscaler_capture, t0 the scene's depth (its
 * first sample when @multisampled), u0 the motion vectors and u1 the depth
 * written, all in space 0. */
int xe_dxil_build_upscaler_capture(int multisampled, XeDxilShaderBinary *binary);
#ifdef __cplusplus
}
#endif
#endif
