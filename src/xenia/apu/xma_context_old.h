/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_APU_XMA_CONTEXT_OLD_H_
#define XENIA_APU_XMA_CONTEXT_OLD_H_

#include <array>

#include "xenia/apu/xma_context.h"
#include "xenia/memory.h"
#include "xenia/xbox.h"

namespace xe {
namespace apu {

// The two decoders before the default one, which schedule packets alike: @master
// is the first of them, the other its later corrections.
class XmaContextOld : public XmaContext {
 public:
  explicit XmaContextOld(bool master = false);
  ~XmaContextOld();

  int Setup(uint32_t id, Memory* memory, uint32_t guest_ptr);
  bool Work();

  void Enable();
  void Clear();
  void Disable();
  void Release();

 private:
  void SwapInputBuffer(XMA_CONTEXT_DATA* data);
  static bool TrySetupNextLoop(XMA_CONTEXT_DATA* data,
                               bool ignore_input_buffer_offset);
  // Past the last packet: goes back to the start of the loop, or is done with
  // the buffer. Whether it moved to the other one.
  bool EndInputBuffer(XMA_CONTEXT_DATA* data, bool looped);
  static int GetSampleRate(int id);
  void Decode(XMA_CONTEXT_DATA* data);
  int PrepareDecoder(int sample_rate, bool is_two_channel);

  // This method should be used ONLY when we're at the last packet of the stream
  // and we want to find offset in next buffer
  uint32_t GetPacketFirstFrameOffset(const XMA_CONTEXT_DATA* data);

  const bool master_;
  uint32_t packets_skip_ = 0;

  bool is_stream_done_ = false;
  uint32_t split_frame_len_ = 0;
  uint32_t split_frame_len_partial_ = 0;
  uint8_t split_frame_padding_start_ = 0;

  // conversion buffer for 2 channel frame
  std::array<uint8_t, kBytesPerFrameChannel * 2> raw_frame_;
};

}  // namespace apu
}  // namespace xe

#endif  // XENIA_APU_XMA_CONTEXT_OLD_H_
