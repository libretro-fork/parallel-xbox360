/**
******************************************************************************
* Xenia : Xbox 360 Emulator Research Project                                 *
******************************************************************************
* Copyright 2021 Ben Vanik. All rights reserved.                             *
* Released under the BSD license - see LICENSE in the root for more details. *
******************************************************************************
*/

#include "xenia/apu/xma_context.h"

#include <cstring>

#include "xenia/apu/xma_decoder.h"
#include "xenia/base/logging.h"
#include "xenia/base/platform.h"
#include "xenia/base/profiling.h"
#include "xenia/memory.h"

#if XE_ARCH_ARM64
#include <arm_neon.h>
#endif



// Credits for most of this code goes to:
// https://github.com/koolkdev/libertyv/blob/master/libav_wrapper/xma2dec.c

namespace xe {
namespace apu {

XmaContext::XmaContext() : turn_ready_(xe_xma_turn_init(&turn_) != 0) {}

XmaContext::~XmaContext() {
  xe_xma_native_dispose(&native_);
  if (turn_ready_) xe_xma_turn_free(&turn_);
}

void XmaContext::Release() {
  // The decoder may be working on it now.
  const Clearing clearing(&turn_);
  assert_true(is_allocated());
  Disable();
  set_is_allocated(false);
  std::memset(memory()->TranslateVirtual(guest_ptr()), 0,
              sizeof(XMA_CONTEXT_DATA));
}

bool XmaContext::AllocateFramePacket() {
  if (xma_frame_) return true;
  if (!xe_xma_native_init(&native_)) return false;
  xma_frame_ = native_.scratch;
  return true;
}

bool XmaContext::MapOutput(const XMA_CONTEXT_DATA& data, xe_ring_buffer* ring) {
  if (xe_xma_output_ring(ring, memory()->TranslatePhysical(0),
                         data.output_buffer_ptr, data.output_buffer_block_count,
                         data.output_buffer_read_offset,
                         data.output_buffer_write_offset)) {
    return true;
  }
  XELOGE("XmaContext {}: no output buffer: {} blocks at {:08X}", id(),
         uint32_t(data.output_buffer_block_count), data.output_buffer_ptr);
  return false;
}

bool XmaContext::SetFramePacketSize(uint32_t size) {
  return xma_frame_ && size && size <= kFrameCapacity;
}

bool XmaContext::DecodeFramePacket(uint32_t size, rwma_frame* frame) {
  xe_xma_raw_span span;
  if (!SetFramePacketSize(size) || size < 2) return false;
  span.data = xma_frame_ + 1;
  span.size = size - 1;
  span.bit_offset = xma_frame_[0] >> 5;
  span.bit_count = (size - 1) * 8 - span.bit_offset - ((xma_frame_[0] >> 2) & 7);
  return xe_xma_native_decode(&native_, &span, frame) != 0;
}

#if XE_ARCH_ARM64
// FCVTNS saturates (NaN -> 0, positive overflow -> INT32_MAX); x86's CVTPS2DQ
// yields the integer indefinite value instead, which PACKSSDW turns into
// -32768. Substitute it so both backends produce identical samples.
static inline int32x4_t ConvertToInt32X64(float32x4_t v) {
  // |v| < 2^31 is false for NaN and the infinities. v == -2^31 also reports
  // false, but its in-range conversion is INT32_MIN too, so this stays exact.
  const uint32x4_t representable = vcaltq_f32(v, vdupq_n_f32(2147483648.0f));
  return vbslq_s32(representable, vcvtnq_s32_f32(v), vdupq_n_s32(INT32_MIN));
}
#endif  // XE_ARCH_ARM64

void XmaContext::ConvertFrame(const uint8_t** samples, bool is_two_channel,
                              uint8_t* output_buffer) {
  // Loop through every sample, convert and drop it into the output array.
  // If more than one channel, we need to interleave the samples from each
  // channel next to each other. Always saturate because decoded output is
  // not limited to [-1, 1] (for example 1.095 as seen in 5454082B).
  constexpr float scale = (1 << 15) - 1;
  auto out = reinterpret_cast<int16_t*>(output_buffer);

  // For testing of vectorized versions, stereo audio is common in 4D5307E6,
  // since the first menu frame; the intro cutscene also has more than 2
  // channels.
#if XE_ARCH_AMD64
  static_assert(kSamplesPerFrame % 8 == 0);
  const auto in_channel_0 = reinterpret_cast<const float*>(samples[0]);
  const __m128 scale_mm = _mm_set1_ps(scale);
  if (is_two_channel && samples[1] != nullptr) {
    const auto in_channel_1 = reinterpret_cast<const float*>(samples[1]);
    const __m128i shufmask =
        _mm_set_epi8(14, 15, 6, 7, 12, 13, 4, 5, 10, 11, 2, 3, 8, 9, 0, 1);
    for (uint32_t i = 0; i < kSamplesPerFrame; i += 4) {
      // Load 8 samples, 4 for each channel.
      __m128 in_mm0 = _mm_loadu_ps(&in_channel_0[i]);
      __m128 in_mm1 = _mm_loadu_ps(&in_channel_1[i]);
      // Rescale.
      in_mm0 = _mm_mul_ps(in_mm0, scale_mm);
      in_mm1 = _mm_mul_ps(in_mm1, scale_mm);
      // Cast to int32.
      __m128i out_mm0 = _mm_cvtps_epi32(in_mm0);
      __m128i out_mm1 = _mm_cvtps_epi32(in_mm1);
      // Saturated cast and pack to int16.
      __m128i out_mm = _mm_packs_epi32(out_mm0, out_mm1);
      // Interleave channels and byte swap.
      out_mm = _mm_shuffle_epi8(out_mm, shufmask);
      // Store, as [out + i * 4] movdqu.
      _mm_storeu_si128(reinterpret_cast<__m128i*>(&out[i * 2]), out_mm);
    }
  } else {
    const __m128i shufmask =
        _mm_set_epi8(14, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 0, 1);
    for (uint32_t i = 0; i < kSamplesPerFrame; i += 8) {
      // Load 8 samples, as [in_channel_0 + i * 4] and
      // [in_channel_0 + i * 4 + 16] movups.
      __m128 in_mm0 = _mm_loadu_ps(&in_channel_0[i]);
      __m128 in_mm1 = _mm_loadu_ps(&in_channel_0[i + 4]);
      // Rescale.
      in_mm0 = _mm_mul_ps(in_mm0, scale_mm);
      in_mm1 = _mm_mul_ps(in_mm1, scale_mm);
      // Cast to int32.
      __m128i out_mm0 = _mm_cvtps_epi32(in_mm0);
      __m128i out_mm1 = _mm_cvtps_epi32(in_mm1);
      // Saturated cast and pack to int16.
      __m128i out_mm = _mm_packs_epi32(out_mm0, out_mm1);
      // Byte swap.
      out_mm = _mm_shuffle_epi8(out_mm, shufmask);
      // Store, as [out + i * 2] movdqu.
      _mm_storeu_si128(reinterpret_cast<__m128i*>(&out[i]), out_mm);
    }
  }
#elif XE_ARCH_ARM64
  // NEON mirror of the SSE2 path above: scale, round-to-nearest convert with
  // cvtps_epi32 semantics, saturating pack to int16, byte-swap to big-endian.
  static_assert(kSamplesPerFrame % 8 == 0);
  const auto in_channel_0 = reinterpret_cast<const float*>(samples[0]);
  const float32x4_t scale_v = vdupq_n_f32(scale);
  if (is_two_channel && samples[1] != nullptr) {
    const auto in_channel_1 = reinterpret_cast<const float*>(samples[1]);
    for (uint32_t i = 0; i < kSamplesPerFrame; i += 4) {
      // Load 4 samples for each channel and rescale.
      const float32x4_t in_l = vld1q_f32(&in_channel_0[i]);
      const float32x4_t in_r = vld1q_f32(&in_channel_1[i]);
      const int32x4_t l32 = ConvertToInt32X64(vmulq_f32(in_l, scale_v));
      const int32x4_t r32 = ConvertToInt32X64(vmulq_f32(in_r, scale_v));
      // Saturated pack to int16.
      const int16x4_t l16 = vqmovn_s32(l32);
      const int16x4_t r16 = vqmovn_s32(r32);
      // Interleave channels, then byte swap each 16-bit sample.
      const int16x4x2_t zipped = vzip_s16(l16, r16);
      const int16x8_t interleaved = vcombine_s16(zipped.val[0], zipped.val[1]);
      const uint8x16_t swapped = vrev16q_u8(vreinterpretq_u8_s16(interleaved));
      vst1q_u8(reinterpret_cast<uint8_t*>(&out[i * 2]), swapped);
    }
  } else {
    for (uint32_t i = 0; i < kSamplesPerFrame; i += 8) {
      // Load 8 samples and rescale.
      const float32x4_t in0 = vld1q_f32(&in_channel_0[i]);
      const float32x4_t in1 = vld1q_f32(&in_channel_0[i + 4]);
      const int32x4_t s0 = ConvertToInt32X64(vmulq_f32(in0, scale_v));
      const int32x4_t s1 = ConvertToInt32X64(vmulq_f32(in1, scale_v));
      // Saturated pack to int16, then byte swap.
      const int16x8_t packed = vcombine_s16(vqmovn_s32(s0), vqmovn_s32(s1));
      const uint8x16_t swapped = vrev16q_u8(vreinterpretq_u8_s16(packed));
      vst1q_u8(reinterpret_cast<uint8_t*>(&out[i]), swapped);
    }
  }
#else
#error ConvertFrame has no implementation for this architecture.
#endif
}

}  // namespace apu
}  // namespace xe
