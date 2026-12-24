/**
******************************************************************************
* Xenia : Xbox 360 Emulator Research Project                                 *
******************************************************************************
* Copyright 2024 Ben Vanik. All rights reserved.                             *
* Released under the BSD license - see LICENSE in the root for more details. *
******************************************************************************
*/

#include "xenia/apu/xma_context_old.h"

#include <algorithm>
#include <cstring>

#include "xenia/apu/xma_decoder.h"
#include "xenia/base/logging.h"
#include "xenia/base/platform.h"
#include "xenia/base/profiling.h"

// Credits for most of this code goes to:
// https://github.com/koolkdev/libertyv/blob/master/libav_wrapper/xma2dec.c

namespace xe {
namespace apu {

XmaContextOld::XmaContextOld(bool master) : master_(master) {}

XmaContextOld::~XmaContextOld() = default;

int XmaContextOld::Setup(uint32_t id, Memory* memory, uint32_t guest_ptr) {
  id_ = id;
  memory_ = memory;
  guest_ptr_ = guest_ptr;
  return AllocateFramePacket() ? 0 : 1;
}

bool XmaContextOld::Work() {
  if (!is_enabled() || !is_allocated()) {
    return false;
  }
  {
    std::lock_guard<xe_mutex> lock(lock_);
    set_is_enabled(false);

    auto context_ptr = memory()->TranslateVirtual(guest_ptr());
    XMA_CONTEXT_DATA data(context_ptr);
    Decode(&data);
    data.Store(context_ptr);
    return true;
  }
}

void XmaContextOld::Enable() {
  std::lock_guard<xe_mutex> lock(lock_);

  auto context_ptr = memory()->TranslateVirtual(guest_ptr());
  XMA_CONTEXT_DATA data(context_ptr);

  XELOGAPU("XmaContext: kicking context {} (buffer {} {}/{} bits)", id(),
           data.current_buffer, data.input_buffer_read_offset,
           (data.current_buffer == 0 ? data.input_buffer_0_packet_count
                                     : data.input_buffer_1_packet_count) *
               kBitsPerPacket);

  data.Store(context_ptr);

  set_is_enabled(true);
}

void XmaContextOld::Clear() {
  std::lock_guard<xe_mutex> lock(lock_);
  XELOGAPU("XmaContext: reset context {}", id());

  auto context_ptr = memory()->TranslateVirtual(guest_ptr());
  XMA_CONTEXT_DATA data(context_ptr);

  data.input_buffer_0_valid = 0;
  data.input_buffer_1_valid = 0;
  data.output_buffer_valid = 0;

  data.output_buffer_read_offset = 0;
  data.output_buffer_write_offset = 0;

  if (!master_) {
    data.input_buffer_read_offset = 0;
    std::memset(xma_frame_, 0, kFrameCapacity);
    split_frame_len_ = 0;
    split_frame_len_partial_ = 0;
    split_frame_padding_start_ = 0;
  }

  data.Store(context_ptr);
}

void XmaContextOld::Disable() {
  std::lock_guard<xe_mutex> lock(lock_);
  XELOGAPU("XmaContext: disabling context {}", id());
  set_is_enabled(false);
}

void XmaContextOld::Release() {
  // Lock it in case the decoder thread is working on it now.
  std::lock_guard<xe_mutex> lock(lock_);
  assert_true(is_allocated());

  set_is_allocated(false);
  auto context_ptr = memory()->TranslateVirtual(guest_ptr());
  std::memset(context_ptr, 0, sizeof(XMA_CONTEXT_DATA));  // Zero it.
}

void XmaContextOld::SwapInputBuffer(XMA_CONTEXT_DATA* data) {
  // No more frames.
  if (data->current_buffer == 0) {
    data->input_buffer_0_valid = 0;
  } else {
    data->input_buffer_1_valid = 0;
  }
  data->current_buffer ^= 1;
  data->input_buffer_read_offset = master_ ? 0 : kBitsPerHeader;
}

bool XmaContextOld::EndInputBuffer(XMA_CONTEXT_DATA* data, bool looped) {
  if (looped || TrySetupNextLoop(data, true)) return false;
  // A buffer that is not one of a stream's is given back with the next kick.
  const bool swap = master_ || (data->input_buffer_0_packet_count == 1 &&
                                data->input_buffer_1_packet_count == 1);
  if (swap) {
    SwapInputBuffer(data);
  } else {
    is_stream_done_ = true;
  }
  return swap;
}

bool XmaContextOld::TrySetupNextLoop(XMA_CONTEXT_DATA* data,
                                     bool ignore_input_buffer_offset) {
  // Setup the input buffer offset if next loop exists.
  // TODO(Pseudo-Kernel): Need to handle loop in the following cases.
  // 1. loop_start == loop_end == 0
  // 2. loop_start > loop_end && loop_count > 0
  if (data->loop_count > 0 && data->loop_start < data->loop_end &&
      (ignore_input_buffer_offset ||
       data->input_buffer_read_offset >= data->loop_end)) {
    // Loop back to the beginning.
    data->input_buffer_read_offset = data->loop_start;
    if (data->loop_count < 255) {
      data->loop_count--;
    }
    return true;
  }
  return false;
}

int XmaContextOld::GetSampleRate(int id) {
  switch (id) {
    case 0:
      return 24000;
    case 1:
      return 32000;
    case 2:
      return 44100;
    case 3:
      return 48000;
  }
  assert_always();
  return 0;
}

void XmaContextOld::Decode(XMA_CONTEXT_DATA* data) {
  SCOPE_profile_cpu_f("apu");

  // What I see:
  // XMA outputs 2 bytes per sample
  // 512 samples per frame (128 per subframe)
  // Max output size is data.output_buffer_block_count * 256

  // This decoder is fed packets (max 4095 per buffer)
  // Packets contain "some" frames
  // 32bit header (big endian)

  // Frames are the smallest thing the SPUs can decode.
  // They can and usually will span packets.

  // Sample rates (data.sample_rate):
  // 0 - 24 kHz
  // 1 - 32 kHz
  // 2 - 44.1 kHz
  // 3 - 48 kHz

  // SPUs also support stereo decoding. (data.is_stereo)

  // Check the output buffer - we cannot decode anything else if it's
  // unavailable.
  if (!data->output_buffer_valid) {
    return;
  }

  // No available data.
  if (!data->input_buffer_0_valid && !data->input_buffer_1_valid) {
    if (master_) data->output_buffer_valid = 0;
    return;
  }

  // XAudio Loops
  // loop_count:
  //  - XAUDIO2_MAX_LOOP_COUNT = 254
  //  - XAUDIO2_LOOP_INFINITE = 255
  // loop_start/loop_end are bit offsets to a specific frame

  // Translate pointers for future use.
  // Sometimes the game will use rolling input buffers. If they do, we cannot
  // assume they form a complete block! In addition, the buffers DO NOT have
  // to be contiguous!
  uint8_t* in0 = data->input_buffer_0_valid
                     ? memory()->TranslatePhysical(data->input_buffer_0_ptr)
                     : nullptr;
  uint8_t* in1 = data->input_buffer_1_valid
                     ? memory()->TranslatePhysical(data->input_buffer_1_ptr)
                     : nullptr;
  uint8_t* current_input_buffer = data->current_buffer ? in1 : in0;

  if (!current_input_buffer) {
    if (master_) {
      // The data is in the other one.
      if (packets_skip_) --packets_skip_;
      SwapInputBuffer(data);
      return;
    }
    XELOGE("XmaContext {}: Error - input buffer pointer is invalid!", id());
    return;
  }

  XELOGAPU(
      "Processing context {} (offset {}, buffer {}, ptr {:p}, output buffer "
      "{:08X}, output buffer count {})",
      id(), data->input_buffer_read_offset, data->current_buffer,
      static_cast<void*>(current_input_buffer), data->output_buffer_ptr,
      data->output_buffer_block_count);

  if (is_stream_done_) {
    is_stream_done_ = false;
    packets_skip_ = 0;
    SwapInputBuffer(data);
    return;
  }

  const uint32_t current_input_packet_count =
      data->GetCurrentInputBufferPacketCount();
  const uint32_t current_input_bits =
      current_input_packet_count * kBitsPerPacket;

  // Output buffers are in raw PCM samples, 256 bytes per block.
  // Output buffer is a ring buffer. We need to write from the write offset
  // to the read offset.
  xe_ring_buffer output;
  if (!MapOutput(*data, &output)) return;

  // We can only decode an entire frame and write it out at a time, so
  // don't save any samples.
  // TODO(JoelLinn): subframes when looping
  size_t output_remaining_bytes = xe_ring_write_count(&output);
  output_remaining_bytes -=
      output_remaining_bytes % (kBytesPerFrameChannel << data->is_stereo);

  // is_dirty_ = true; // TODO
  // is_dirty_ = false;  // TODO
  assert_false(data->stop_when_done);
  assert_false(data->interrupt_when_done);
  // Decode until we can't write any more data.
  while (output_remaining_bytes > 0) {
    if (!data->input_buffer_0_valid && !data->input_buffer_1_valid) {
      // Out of data.
      break;
    }
    // Setup the input buffer if we are at loop_end.
    // The input buffer must not be swapped out until all loops are processed.
    bool reuse_input_buffer = TrySetupNextLoop(data, false);

    // Where are we in the buffer (in XMA jargon)
    int32_t packet_idx, frame_idx, frame_count;
    uint8_t* packet;
    int frame_last_split;
    xe_bit_stream stream;

    if (!master_ && data->input_buffer_read_offset > current_input_bits) {
      XELOGE(
          "XmaContext {}: Error - Provided input offset exceed input buffer "
          "size! ({} > {})",
          id(), data->input_buffer_read_offset, current_input_bits);
      SwapInputBuffer(data);
      return;
    }
    // if we had a buffer swap try to skip packets first
    if (packets_skip_ > 0) {
      packet_idx = xe_xma_packet_at(current_input_packet_count,
                                    data->input_buffer_read_offset);
      while (packets_skip_ > 0) {
        packets_skip_--;
        packet_idx++;
        if (uint32_t(packet_idx) >= current_input_packet_count + !master_) {
          EndInputBuffer(data, reuse_input_buffer);
          return;
        }
      }
      // invalid frame pointer but needed for us
      data->input_buffer_read_offset = packet_idx * kBitsPerPacket;
      // continue;
    }

    if (split_frame_len_) {
      // handle a frame that was split over two packages
      packet_idx = xe_xma_packet_at(current_input_packet_count,
                                    data->input_buffer_read_offset);
      if (packet_idx < 0) {
        // The rest of the frame is not in the buffer.
        split_frame_len_ = 0;
        split_frame_len_partial_ = 0;
        split_frame_padding_start_ = 0;
        SwapInputBuffer(data);
        return;
      }
      packet = current_input_buffer + packet_idx * kBytesPerPacket;
      frame_count = xe_xma_frame_count(packet, master_, &frame_last_split);
      frame_idx = -1;

      xe_bit_stream_init(
          &stream, packet,
          (current_input_packet_count - packet_idx) * kBitsPerPacket);
      xe_bit_stream_set_offset(&stream, kBitsPerHeader);

      if (split_frame_len_ > XE_XMA_LENGTH_NONE) {
        if (split_frame_len_partial_ >= 15 || split_frame_padding_start_ > 7) {
          data->parser_error_status = 4;
          return;
        }
        // TODO write CopyPeekMethod
        auto offset = stream.offset_bits;
        xe_bit_stream_copy(
            &stream,
            xma_frame_ + 1 +
                ((split_frame_len_partial_ + split_frame_padding_start_) / 8),
            15 - split_frame_len_partial_);
        xe_bit_stream_set_offset(&stream, offset);
        xe_bit_stream slen;
        xe_bit_stream_init(&slen, xma_frame_ + 1, kFrameCapacity * 8 - 8);
        xe_bit_stream_set_offset(&slen, split_frame_padding_start_);
        split_frame_len_ = static_cast<uint32_t>(xe_bit_stream_read(&slen, 15));
      }

      xe_xma_packet_span checked_frame;
      if (split_frame_len_partial_ > split_frame_len_ ||
          !xe_xma_packet_layout(split_frame_len_, split_frame_padding_start_,
              kFrameCapacity, &checked_frame)) {
        data->parser_error_status = 4;
        return;
      }

      // A frame can claim to be longer than what is left of the buffer.
      auto offset = xe_bit_stream_copy(
          &stream,
          xma_frame_ + 1 +
              ((split_frame_len_partial_ + split_frame_padding_start_) / 8),
          std::min<size_t>(split_frame_len_ - split_frame_len_partial_,
                           xe_bit_stream_remaining(&stream)));
      assert_true(offset ==
                  (split_frame_padding_start_ + split_frame_len_partial_) % 8);
    } else {
      if (data->input_buffer_read_offset % kBitsPerPacket == 0) {
        // Invalid offset. Go ahead and set it.
        const int32_t packet_number = xe_xma_packet_at(
            current_input_packet_count, data->input_buffer_read_offset);
        if (packet_number == -1) {
          return;
        }
        data->input_buffer_read_offset += xe_xma_packet_first_frame(
            current_input_buffer + kBytesPerPacket * packet_number);
      }

      packet_idx = xe_xma_packet_at(current_input_packet_count,
                                    data->input_buffer_read_offset);
      packet = current_input_buffer + packet_idx * kBytesPerPacket;
      frame_idx = -1;
      if (packet_idx >= 0) {
        frame_idx = xe_xma_frame_index(
            packet, data->input_buffer_read_offset % kBitsPerPacket);
      }
      if (frame_idx < 0) {
        XELOGAPU("XmaContext {}: Error - Invalid read offset {}!", id(),
                 data->input_buffer_read_offset);
        SwapInputBuffer(data);
        return;
      }

      // frames that belong to this packet
      frame_count = xe_xma_frame_count(packet, master_, &frame_last_split);

      PrepareDecoder(data->sample_rate, bool(data->is_stereo));

      // Current frame is split to next packet:
      bool frame_is_split = frame_last_split && (frame_idx >= frame_count - 1);

      xe_bit_stream_init(&stream, packet, kBitsPerPacket);
      xe_bit_stream_set_offset(&stream,
                               data->input_buffer_read_offset % kBitsPerPacket);
      split_frame_len_partial_ =
          static_cast<uint32_t>(xe_bit_stream_remaining(&stream));
      if (split_frame_len_partial_ >= 15) {
        split_frame_len_ = static_cast<uint32_t>(xe_bit_stream_peek(&stream, 15));
      } else {
        // assert_always();
        split_frame_len_ = XE_XMA_LENGTH_NONE + 1;
      }
      if (split_frame_len_ < 15) {
        data->parser_error_status = 4;
        return;
      }
      assert_true(frame_is_split ==
                  (split_frame_len_ > split_frame_len_partial_));

      // TODO fix bitstream copy
      std::memset(xma_frame_, 0, kFrameCapacity);

      {
        const uint32_t bits_to_copy =
            std::min(split_frame_len_, split_frame_len_partial_);

        if (!master_ && !xe_bit_stream_offset_valid(&stream, bits_to_copy)) {
          XELOGAPU(
              "XmaContext {}: Error - Invalid amount of bits to copy! "
              "split_frame_len: {}, split_partial: {}, offset_bits: {}",
              id(), split_frame_len_, split_frame_len_partial_,
              stream.offset_bits);
          SwapInputBuffer(data);
          return;
        }
        auto offset = xe_bit_stream_copy(&stream, xma_frame_ + 1, bits_to_copy);
        assert_true(offset < 8);
        split_frame_padding_start_ = static_cast<uint8_t>(offset);
      }

      if (frame_is_split) {
        // go to next xma packet of this stream
        packets_skip_ = xe_xma_packet_skip(packet) + 1;
        while (packets_skip_ > 0) {
          packets_skip_--;
          packet += kBytesPerPacket;
          packet_idx++;
          if (uint32_t(packet_idx) >= current_input_packet_count) {
            EndInputBuffer(data, reuse_input_buffer);
            return;
          }
        }
        // TODO guest might read this:
        data->input_buffer_read_offset = packet_idx * kBitsPerPacket;
        continue;
      }
    }

    xe_xma_packet_span packet_span;
    if (!xe_xma_packet_layout(split_frame_len_, split_frame_padding_start_,
          kFrameCapacity, &packet_span) || !SetFramePacketSize(packet_span.size)) {
      if (!master_) data->parser_error_status = 4;
      return;
    }

    xma_frame_[0] = packet_span.header;

    split_frame_len_ = 0;
    split_frame_len_partial_ = 0;
    split_frame_padding_start_ = 0;

    rwma_frame decoded;
    const uint8_t* samples[2];
    if (!DecodeFramePacket(packet_span.size, &decoded)) {
      if (!master_) {
        data->parser_error_status = 4;
        SwapInputBuffer(data);
      }
      return;
    }
    samples[0] = reinterpret_cast<const uint8_t*>(decoded.planes[0]);
    samples[1] = decoded.channels == 2
        ? reinterpret_cast<const uint8_t*>(decoded.planes[1]) : nullptr;
    {
      ConvertFrame(samples, decoded.channels == 2, raw_frame_.data());
      auto byte_count = kBytesPerFrameChannel << data->is_stereo;
      assert_true(output_remaining_bytes >= byte_count);
      xe_ring_write(&output, raw_frame_.data(), byte_count);
      output_remaining_bytes -= byte_count;
      data->output_buffer_write_offset = output.write_offset / kOutputBytesPerBlock;

      // Where the next frame of the packet begins: its first, after the end
      // of one from an earlier packet.
      uint32_t offset =
          frame_idx < 0 ? xe_xma_packet_first_frame(packet)
                        : xe_xma_frame_after(
                              packet,
                              data->input_buffer_read_offset % kBitsPerPacket);

      XELOGAPU(
          "XmaContext {}: Next Offset: {} (Frame: {}/{} Packet: {}/{} Packet "
          "Skip: {} - {})",
          id(), offset, frame_idx, frame_count - 1, packet_idx,
          current_input_packet_count, xe_xma_packet_skip(packet),
          data->input_buffer_read_offset);
      if (frame_idx + 1 >= frame_count || !offset) {
        // Skip to next packet (no split frame)
        packets_skip_ = xe_xma_packet_skip(packet) + 1;
        while (packets_skip_ > 0) {
          packets_skip_--;
          packet_idx++;
          if (uint32_t(packet_idx) >= current_input_packet_count) {
            const bool swapped = EndInputBuffer(data, reuse_input_buffer);
            if (!master_ && swapped) {
              data->input_buffer_read_offset = GetPacketFirstFrameOffset(data);
            }
            if (!master_ && (swapped || is_stream_done_) &&
                output.write_offset == output.read_offset) {
              data->output_buffer_valid = 0;
            }
            return;
          }
        }
        // TODO(Gliniak): There might be an edge-case when we're in packet 26/27
        // and the packet has no frame in it, its first frame offset past its
        // end.
        offset = xe_xma_packet_first_frame(current_input_buffer +
                                           packet_idx * kBytesPerPacket);
      }
      offset += packet_idx * kBitsPerPacket;
      assert_true(data->input_buffer_read_offset < offset);
      data->input_buffer_read_offset = offset;
    }
  }

  // assert_true((split_frame_len_ != 0) == (data->input_buffer_read_offset ==
  // 0));

  // The game will kick us again with a new output buffer later.
  // It's important that we only invalidate this if we actually wrote to it!!
  if (output.write_offset == output.read_offset) {
    data->output_buffer_valid = 0;
  }
}

uint32_t XmaContextOld::GetPacketFirstFrameOffset(
    const XMA_CONTEXT_DATA* data) {
  if (!data->IsCurrentInputBufferValid() ||
      !data->GetCurrentInputBufferPacketCount()) {
    return kBitsPerHeader;
  }
  return xe_xma_packet_first_frame(
      memory()->TranslatePhysical(data->GetCurrentInputBufferAddress()));
}

int XmaContextOld::PrepareDecoder(int sample_rate, bool is_two_channel) {
  return xe_xma_native_configure(&native_, GetSampleRate(sample_rate),
                                 is_two_channel ? 2 : 1);
}

}  // namespace apu
}  // namespace xe
