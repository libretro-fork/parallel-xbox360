/**
******************************************************************************
* Xenia : Xbox 360 Emulator Research Project                                 *
******************************************************************************
* Copyright 2024 Xenia Canary. All rights reserved.                          *
* Released under the BSD license - see LICENSE in the root for more details. *
******************************************************************************
*/

#include "xenia/apu/xma_context_new.h"

#include <algorithm>

#include "libretro/core_xma_payload.h"

#include "xenia/base/logging.h"
#include "xenia/base/platform.h"
#include "xenia/base/profiling.h"

namespace xe {
namespace apu {

XmaContextNew::XmaContextNew() = default;

XmaContextNew::~XmaContextNew() = default;

int XmaContextNew::Setup(uint32_t id, Memory* memory, uint32_t guest_ptr) {
  id_ = id;
  memory_ = memory;
  guest_ptr_ = guest_ptr;
  return xe_xma_native_init(&native_) ? 0 : 1;
}

bool XmaContextNew::CaptureState(xe_xma_owner_view* out) const {
  xe_xma_owner_view view;
  uint32_t offset, bytes;
  memset(&view, 0, sizeof(view));
  if (!out || !native_.codec) return false;
  view.state.version = 2;
  view.state.id = id_;
  view.state.guest_ptr = guest_ptr_;
  view.state.allocated = is_allocated();
  view.state.enabled = is_enabled();
  view.state.pending_blocks = current_frame_remaining_subframes_;
  view.state.loop_limit = loop_frame_output_limit_;
  view.state.loop_start_pending = loop_start_skip_pending_;
  if (!xe_xma_native_capture(&native_, &view.codec)) return false;
  view.state.rate = native_.rate;
  view.state.channels = native_.channels;
  if (view.state.pending_blocks && current_frame_total_subframes_ != view.state.channels * 4)
    return false;
  if (!xe_xma_owner_layout(&view.state, &offset, &bytes)) return false;
  view.pcm = bytes ? raw_frame_ + offset : 0;
  view.pcm_bytes = bytes;
  *out = view;
  return true;
}

bool XmaContextNew::PrepareState(const xe_xma_owner_view* source,
                                xe_xma_owner_stage* stage) const {
  xe_xma_owner_view view;
  xe_xma_owner_stage prepared;
  rwma_config cfg;
  rwma_t* candidate = 0;
  uint32_t offset, bytes;
  if (!source || !stage || stage->candidate || stage->owner || !native_.codec) return false;
  view = *source;
  if (!xe_xma_owner_plan(&view, id_, guest_ptr_, &offset, &bytes)) return false;
  memset(&cfg, 0, sizeof(cfg));
  cfg.codec = RWMA_XMA_RAW; cfg.sample_rate = 48000; cfg.channels = 2;
  if (rwma_create(&candidate, &cfg)) return false;
  if (view.state.rate && (rwma_xma_configure(candidate,view.state.rate,view.state.channels) ||
        rwma_xma_restore(candidate,&view.codec))) {
    rwma_free(candidate);
    return false;
  }
  memset(&prepared, 0, sizeof(prepared));
  prepared.state = view.state;
  prepared.pcm = view.pcm;
  prepared.pcm_bytes = bytes;
  prepared.candidate = candidate;
  prepared.owner = this;
  prepared.previous = native_.codec;
  *stage = prepared;
  return true;
}

bool XmaContextNew::CanCommitState(const xe_xma_owner_stage* stage) const {
  rwma_xma_view view;
  uint32_t offset, bytes;
  if (!stage || stage->owner != this || !stage->candidate ||
      stage->previous != native_.codec || stage->state.id != id_ ||
      stage->state.guest_ptr != guest_ptr_ ||
      !xe_xma_owner_layout(&stage->state,&offset,&bytes) ||
      stage->pcm_bytes != bytes || (!!stage->pcm != !!bytes) ||
      (bytes && (uintptr_t)stage->pcm > UINTPTR_MAX-bytes) ||
      stage->candidate == native_.codec || rwma_xma_capture(stage->candidate,&view)) return false;
  if (stage->state.rate) return view.state.sample_rate == stage->state.rate &&
      view.state.channels == stage->state.channels && !view.state.drained;
  return !view.state.pending && !view.state.failed && !view.state.drained;
}

bool XmaContextNew::CommitState(xe_xma_owner_stage* stage) {
  if (!CanCommitState(stage)) return false;
  CommitPreparedState(stage);
  return true;
}

void XmaContextNew::CommitPreparedState(xe_xma_owner_stage* stage) {
  rwma_t* previous;
  rwma_xma_view view;
  uint32_t bytes = stage->state.pending_blocks * 256;
  uint32_t offset = bytes ? stage->state.channels * 1024 - bytes : 0;
  if (bytes) memmove(raw_frame_+offset,stage->pcm,bytes);
  previous = native_.codec;
  native_.codec = stage->candidate;
  native_.rate = stage->state.rate;
  native_.channels = stage->state.channels;
  rwma_xma_capture(native_.codec,&view);
  native_.damaged = view.state.failed;
  current_frame_remaining_subframes_ = stage->state.pending_blocks;
  current_frame_total_subframes_ = bytes ? (uint8_t)(stage->state.channels*4) : 0;
  loop_frame_output_limit_ = stage->state.loop_limit;
  loop_start_skip_pending_ = stage->state.loop_start_pending != 0;
  remaining_subframe_blocks_in_output_buffer_ = 0;
  set_is_allocated(stage->state.allocated != 0);
  set_is_enabled(stage->state.enabled != 0);
  memset(stage,0,sizeof(*stage));
  rwma_free(previous);
}

void XmaContextNew::DiscardState(xe_xma_owner_stage* stage) {
  if (!stage) return;
  rwma_free(stage->candidate);
  memset(stage,0,sizeof(*stage));
}

bool XmaContextNew::Work() {
  if (!is_enabled() || !is_allocated()) {
    return false;
  }

  std::lock_guard<xe_mutex> lock(lock_);
  set_is_enabled(false);

  auto context_ptr = memory()->TranslateVirtual(guest_ptr());
  XMA_CONTEXT_DATA data(context_ptr);
  const XMA_CONTEXT_DATA initial_data = data;

  if (!data.output_buffer_valid) {
    return true;
  }

  xe_ring_buffer output;
  if (!MapOutput(data, &output)) return true;
  remaining_subframe_blocks_in_output_buffer_ =
      (int32_t)(xe_ring_write_count(&output) / kOutputBytesPerBlock);

  if (data.IsConsumeOnlyContext()) {
    // Nothing to drain — don't touch the context or we'll reset the
    // game's output buffer offsets, causing stale PCM to be re-read.
    if (current_frame_remaining_subframes_ == 0) {
      return true;
    }
    XELOGAPU("XmaContext {}: Consume-only context, draining subframes", id());
    Consume(&output, &data);
    data.output_buffer_write_offset =
        output.write_offset / kOutputBytesPerBlock;

    if (output.read_offset == output.write_offset) {
      data.output_buffer_valid = false;
    }
    StoreContextMerged(data, initial_data, context_ptr);
    return true;
  }

  // Minimum free blocks needed before attempting a decode.
  // Use the number of subframes Consume() will actually write per iteration
  // (= subframe_decode_count, clamped to 1) plus any headroom requested by
  // output_buffer_padding.  Using a full-frame worth of space (the old
  // formula) was far too restrictive: games like TGM Ace use
  // subframe_decode_count=2 on a small ring buffer and never had 8 free
  // blocks available, causing the decoder to permanently stall.
  const uint32_t effective_sdc =
      std::max(static_cast<uint32_t>(1), data.subframe_decode_count);
  const int32_t minimum_subframe_decode_count =
      static_cast<int32_t>(effective_sdc) + data.output_buffer_padding;

  // We don't have enough space to even make one pass
  // Waiting for decoder to return more space.
  if (minimum_subframe_decode_count >
      remaining_subframe_blocks_in_output_buffer_) {
    XELOGD("XmaContext {}: No space for subframe decoding {}/{}!", id(),
           minimum_subframe_decode_count,
           remaining_subframe_blocks_in_output_buffer_);
    StoreContextMerged(data, initial_data, context_ptr);
    return true;
  }

  uint32_t silent_rounds = 0;
  while (remaining_subframe_blocks_in_output_buffer_ >=
         minimum_subframe_decode_count) {
    XELOGAPU(
        "XmaContext {}: Write Count: {}, Capacity: {} - {} {} Subframes: {} "
        "Padding: {}",
        id(), xe_ring_write_count(&output),
        remaining_subframe_blocks_in_output_buffer_,
        data.input_buffer_0_valid + (data.input_buffer_1_valid << 1),
        data.output_buffer_valid, data.subframe_decode_count,
        data.output_buffer_padding);

    const uint32_t pre_decode_offset = data.input_buffer_read_offset;
    const uint8_t pre_remaining_subframes = current_frame_remaining_subframes_;

    const bool looped = Decode(&data);
    const uint32_t written = Consume(&output, &data);

    // Don't abandon a partially consumed frame. Consume() hands over at most
    // subframe_decode_count blocks per pass so the pass that exhausts the
    // input typically leaves the rest of the frame undelivered. Work() has
    // already cleared is_enabled_ and only XMAEnableContext sets it again.
    // Game polling for the remainder therefore never kicks and nothing
    // else can ever deliver it so keep draining until the frame is out.
    if ((!data.IsAnyInputBufferValid() || data.error_status == 4) &&
        current_frame_remaining_subframes_ == 0) {
      XELOGAPU(
          "XmaContext {}: Work loop exit - buffers_valid={} error_status={}",
          id(), data.IsAnyInputBufferValid(), data.error_status);
      break;
    }

    // If Decode didn't advance the read offset and produced no new frame,
    // we can't make progress. Break to avoid spinning.
    // Only check when there were no pending subframes — if we entered this
    // iteration with subframes remaining, Decode() intentionally skipped
    // (offset unchanged) while Consume() drained the frame.
    if (pre_remaining_subframes == 0 &&
        data.input_buffer_read_offset == pre_decode_offset &&
        current_frame_remaining_subframes_ == 0) {
      XELOGAPU(
          "XmaContext {}: Decode stalled at offset {} (no progress), "
          "waiting for next buffer",
          id(), pre_decode_offset);
      break;
    }

    // An endless loop none of whose frames decode moves on forever.
    if (xe_xma_loop_is_silent(&silent_rounds,
                              looped && data.loop_count == 255, written)) {
      XELOGW("XmaContext {}: Endless loop {} to {} has no sound in it", id(),
             data.loop_start, data.loop_end);
      break;
    }
  }

  // Publish only actual decoder progress. Input starvation does not consume
  // PCM: moving this cursor to the guest read cursor would discard unread
  // samples, including a final frame drained after its input buffer expired.
  data.output_buffer_write_offset = output.write_offset / kOutputBytesPerBlock;

  // Signal the game that the output buffer is full
  if (remaining_subframe_blocks_in_output_buffer_ == 0 &&
      output.read_offset == output.write_offset) {
    XELOGAPU("XmaContext {}: Output ring buffer is full, invalidating output",
             id());
    data.output_buffer_valid = 0;
  }

  XELOGAPU("XmaContext {}: Read Output: {} Write Output: {}", id(),
           data.output_buffer_read_offset, data.output_buffer_write_offset);

  StoreContextMerged(data, initial_data, context_ptr);
  return true;
}

void XmaContextNew::Enable() { set_is_enabled(true); }

void XmaContextNew::Clear() {
  std::lock_guard<xe_mutex> lock(lock_);

  auto context_ptr = memory()->TranslateVirtual(guest_ptr());
  XMA_CONTEXT_DATA data(context_ptr);
  ClearLocked(&data);
  data.Store(context_ptr);
}

void XmaContextNew::ClearLocked(XMA_CONTEXT_DATA* data) {
  XELOGAPU("XmaContext: reset context {}", id());

  data->input_buffer_0_valid = 0;
  data->input_buffer_1_valid = 0;
  data->output_buffer_valid = 0;

  data->input_buffer_read_offset = kBitsPerPacketHeader;
  data->output_buffer_read_offset = 0;
  data->output_buffer_write_offset = 0;

  current_frame_remaining_subframes_ = 0;
  current_frame_total_subframes_ = 0;
  loop_frame_output_limit_ = 0;
  loop_start_skip_pending_ = false;
}

void XmaContextNew::Disable() { set_is_enabled(false); }

void XmaContextNew::Release() {
  // Lock it in case the decoder thread is working on it now.
  std::lock_guard<xe_mutex> lock(lock_);
  assert_true(is_allocated());

  set_is_allocated(false);
  auto context_ptr = memory()->TranslateVirtual(guest_ptr());
  std::memset(context_ptr, 0, sizeof(XMA_CONTEXT_DATA));  // Zero it.
}

int XmaContextNew::GetSampleRate(int id) {
  return kIdToSampleRate[std::min(id, 3)];
}

void XmaContextNew::SwapInputBuffer(XMA_CONTEXT_DATA* data) {
  // No more frames.
  XELOGAPU("XmaContext: SwapInputBuffer from buffer {} to {}",
           data->current_buffer, data->current_buffer ^ 1);
  if (data->current_buffer == 0) {
    data->input_buffer_0_valid = 0;
  } else {
    data->input_buffer_1_valid = 0;
  }
  data->current_buffer ^= 1;
  data->input_buffer_read_offset = kBitsPerPacketHeader;
}

uint32_t XmaContextNew::Consume(
    xe_ring_buffer* XE_RESTRICT output,
    const XMA_CONTEXT_DATA* const XE_RESTRICT data) {
  uint8_t total_subframes;
  if (!current_frame_remaining_subframes_) {
    return 0;
  }

  total_subframes = current_frame_total_subframes_;
  if ((total_subframes != 4 && total_subframes != 8) ||
      current_frame_remaining_subframes_ > total_subframes) {
    // Invalid private state must not form a wrapped source offset or spin Work.
    current_frame_remaining_subframes_ = 0;
    current_frame_total_subframes_ = 0;
    loop_frame_output_limit_ = 0;
    return 0;
  }

  // Check if the loop end truncation limit has been reached.
  // Total subframes for this frame minus remaining gives how many have already
  // been consumed.  If that reaches the limit, discard the rest.
  if (loop_frame_output_limit_ > 0) {
    const uint8_t consumed =
        total_subframes - current_frame_remaining_subframes_;
    if (consumed >= loop_frame_output_limit_) {
      // Charge headroom as if the frame completed normally so the Work()
      // loop doesn't overestimate available output space.
      XELOGAPU(
          "XmaContext {}: Loop end truncation: discarding {} remaining "
          "subframes (limit {})",
          id(), current_frame_remaining_subframes_, loop_frame_output_limit_);
      remaining_subframe_blocks_in_output_buffer_ -=
          data->output_buffer_padding;
      current_frame_remaining_subframes_ = 0;
      loop_frame_output_limit_ = 0;
      return 0;
    }
  }

  // Guard against subframe_decode_count == 0 which would cause zero progress
  // and an infinite loop in Work().  Treat 0 as 1 (minimum progress).
  const uint8_t effective_sdc =
      std::max(static_cast<uint32_t>(1), data->subframe_decode_count);
  int8_t subframes_to_write = std::min(
      (int8_t)current_frame_remaining_subframes_, (int8_t)effective_sdc);

  // Clamp to loop end limit if active.
  if (loop_frame_output_limit_ > 0) {
    const uint8_t consumed =
        total_subframes - current_frame_remaining_subframes_;
    const int8_t remaining_until_limit =
        (int8_t)(loop_frame_output_limit_ - consumed);
    if (subframes_to_write > remaining_until_limit) {
      subframes_to_write = remaining_until_limit;
    }
  }

  // A drain may find less room than a pass wants: what the title has not read
  // yet is not written over.
  if (subframes_to_write > remaining_subframe_blocks_in_output_buffer_) {
    subframes_to_write =
        (int8_t)std::max(remaining_subframe_blocks_in_output_buffer_, 0);
  }

  const uint8_t raw_frame_read_offset =
      (uint8_t)(total_subframes - current_frame_remaining_subframes_);

  const uint32_t written = (uint32_t)xe_ring_write(
      output, raw_frame_ + (kOutputBytesPerBlock * raw_frame_read_offset),
      subframes_to_write * kOutputBytesPerBlock);

  // Reserve extra blocks as headroom when unk_skip_decode is set.
  // Only apply when the frame is fully consumed to avoid double-counting.
  const int8_t headroom =
      (current_frame_remaining_subframes_ - subframes_to_write == 0)
          ? data->output_buffer_padding
          : 0;

  remaining_subframe_blocks_in_output_buffer_ -= subframes_to_write + headroom;
  current_frame_remaining_subframes_ -= subframes_to_write;

  XELOGAPU("XmaContext {}: Consume: {} - {} - {} - {} - {}", id(),
           remaining_subframe_blocks_in_output_buffer_,
           data->output_buffer_write_offset, data->output_buffer_read_offset,
           output->write_offset, current_frame_remaining_subframes_);
  return written;
}

bool XmaContextNew::Decode(XMA_CONTEXT_DATA* data) {
  int reconfigure;
  rwma_frame decoded;
  xe_xma_raw_span frame_span;
  const uint8_t* samples[2];
  uint32_t retry_offset = 0, retry_control = 0;
  bool looped = false;
  SCOPE_profile_cpu_f("apu");

  // No available data.
  if (!data->IsAnyInputBufferValid()) {
    XELOGAPU("XmaContext {}: Decode skipped - no valid input buffers", id());
    // data->error_status = 4;
    return looped;
  }

  if (current_frame_remaining_subframes_ > 0) {
    return looped;
  }

  reconfigure = native_.rate != (unsigned)GetSampleRate(data->sample_rate) ||
      native_.channels != (data->is_stereo ? 2u : 1u);
  if (reconfigure) {
    // Only a profile change needs rollback metadata. Keep the unchanged-format
    // path free of context copies and preserve setup timing for invalid packets.
    retry_offset = data->input_buffer_read_offset;
    retry_control = data->input_buffer_0_valid | (data->input_buffer_1_valid << 1) |
        (data->current_buffer << 2) | (data->loop_count << 3) |
        ((uint32_t)loop_start_skip_pending_ << 11);
  }

  if (!data->IsCurrentInputBufferValid()) {
    XELOGAPU("XmaContext {}: Current buffer {} invalid, swapping to other",
             id(), data->current_buffer);
    SwapInputBuffer(data);
    if (!data->IsCurrentInputBufferValid()) {
      XELOGAPU("XmaContext {}: Both buffers invalid after swap, aborting",
               id());
      return looped;
    }
  }

  uint8_t* current_input_buffer = GetCurrentInputBuffer(data);

  // Detect if we're about to decode the loop end frame (before
  // UpdateLoopStatus may reset the offset).
  bool is_loop_end_frame = false;
  if (data->loop_count > 0) {
    const uint32_t loop_end = std::max(kBitsPerPacketHeader, data->loop_end);
    is_loop_end_frame = (data->input_buffer_read_offset == loop_end);
  }

  looped = UpdateLoopStatus(data);

  XELOGAPU(
      "Processing context {} (offset {}, buffer {}, ptr {:p}, output buffer "
      "{:08X}, output buffer count {})",
      id(), data->input_buffer_read_offset, data->current_buffer,
      static_cast<void*>(current_input_buffer), data->output_buffer_ptr,
      data->output_buffer_block_count);

  // Games like Dirt 2 can kick the decoder with read offset 0 (pointing into
  // the packet header) before filling in a valid offset. Clamp to the first
  // valid data position to avoid rejecting the packet entirely.
  if (data->input_buffer_read_offset < kBitsPerPacketHeader) {
    XELOGW(
        "XmaContext {}: Read offset {} is inside packet header, clamping to {}",
        id(), data->input_buffer_read_offset, kBitsPerPacketHeader);
    data->input_buffer_read_offset = kBitsPerPacketHeader;
  }

  const uint32_t current_input_packet_count =
      data->GetCurrentInputBufferPacketCount();
  const int32_t packet_index = xe_xma_packet_at(
      current_input_packet_count, data->input_buffer_read_offset);

  if (packet_index == -1) {
    XELOGE("XmaContext {}: Invalid packet index. Input read offset: {}", id(),
           data->input_buffer_read_offset);
    return looped;
  }

  uint8_t* packet = current_input_buffer + (packet_index * kBytesPerPacket);
  const uint32_t packet_first_frame_offset = xe_xma_packet_first_frame(packet);
  uint32_t relative_offset = data->input_buffer_read_offset % kBitsPerPacket;

  // If the read offset is before the first frame in this packet we're in the
  // tail of a split frame from the previous packet.  We don't have the
  // beginning of that frame so skip ahead to the first complete frame.
  // This also guards against games that kick the decoder with an offset
  // pointing into the packet header (e.g. Dirt 2).
  if (relative_offset < packet_first_frame_offset) {
    XELOGAPU(
        "XmaContext {}: Skipping split frame tail in packet {} "
        "(offset {} -> first frame {})",
        id(), packet_index, relative_offset, packet_first_frame_offset);
    data->input_buffer_read_offset =
        (packet_index * kBitsPerPacket) + packet_first_frame_offset;
    relative_offset = packet_first_frame_offset;
  }
  const uint32_t skip_count = xe_xma_packet_skip(packet);

  // Full packet skip — no new frames begin in this packet (XMA2: 0xFF,
  // XMA1: lower 8 bits of 0x7FF also reads as 0xFF).  Advance to the
  // next sequential packet instead of trying to parse frames.
  if (skip_count == XE_XMA_SKIP_ALL) {
    XELOGAPU("XmaContext {}: Full packet skip (0xFF) at packet {}/{}", id(),
             packet_index, current_input_packet_count);
    const uint32_t next_packet_index_skip = packet_index + 1;
    uint32_t next_input_offset = GetNextPacketReadOffset(
        data, next_packet_index_skip, current_input_packet_count);
    if (next_packet_index_skip >= current_input_packet_count ||
        next_input_offset == kBitsPerPacketHeader) {
      SwapInputBuffer(data);
    }
    data->input_buffer_read_offset = next_input_offset;
    return looped;
  }

  xe_xma_frame_info frame;
  FindFrame(&frame, packet, relative_offset);

  // Games can write loop_start one bit short of the frame boundary.
  if (loop_start_skip_pending_ &&
      frame.offset != relative_offset) {
    XELOGAPU(
        "XmaContext {}: loop_start {} is not a frame boundary in packet {}, "
        "resolving to {}",
        id(), relative_offset, packet_index, frame.offset);
    relative_offset = frame.offset;
    data->input_buffer_read_offset =
        (packet_index * kBitsPerPacket) + relative_offset;
    FindFrame(&frame, packet, relative_offset);
  }

  const uint32_t packet_to_skip = skip_count + 1;
  const uint32_t next_packet_index = packet_index + packet_to_skip;

  xe_xma_payload_view payload = {
      packet + kBytesPerPacketHeader, nullptr, kBytesPerPacketData, 0};
  if (relative_offset < kBitsPerPacketHeader ||
      relative_offset >= kBitsPerPacket) {
    data->error_status = 4;
    return looped;
  }

  // Frame header split across packet boundary — combine packets to read
  // the full 15-bit header and resolve the real frame size.
  const bool found = frame.size != 0;
  if (!found) {
    XELOGAPU(
        "XmaContext {}: Split frame header at packet {} boundary, "
        "combining with next packet {}",
        id(), packet_index, next_packet_index);
    const uint8_t* next_packet =
        GetNextPacket(data, next_packet_index, current_input_packet_count);
    if (!next_packet) {
      // Next buffer not available yet.  We can't resolve the split header
      // without it, so consume (swap) the current buffer and move on.
      XELOGAPU(
          "XmaContext {}: Split frame header at packet {}, next buffer "
          "unavailable — swapping input buffer",
          id(), packet_index);
      SwapInputBuffer(data);
      return looped;
    }
    payload.second = next_packet + kBytesPerPacketHeader;
    payload.second_size = kBytesPerPacketData;
    uint32_t frame_size;
    if (!xe_xma_payload_length(&payload,
          relative_offset - kBitsPerPacketHeader, &frame_size)) {
      data->error_status = 4;
      return looped;
    }
    if (frame_size == XE_XMA_LENGTH_NONE) {
      XELOGW(
          "XmaContext {}: Split header resolved to kMaxFrameLength (0x7FFF), "
          "setting error_status=4",
          id());
      // Matching split-body error handling below; correct error code unknown.
      data->error_status = 4;
      return looped;
    }
    frame.size = (uint32_t)frame_size;
  }

  const uint32_t remaining_packet_bits = kBitsPerPacket - relative_offset;
  const uint32_t bits_to_copy = std::min(remaining_packet_bits, frame.size);

  if (bits_to_copy == 0) {
    XELOGE("XmaContext {}: There is no bits to copy!", id());
    SwapInputBuffer(data);
    return looped;
  }

  // A frame that reaches the packet's end is its last, whatever number of them
  // the packet's header claims: the next would be the first again, for ever if
  // none decodes. An offset where no frame begins does go back to the first.
  const bool is_last_frame = xe_xma_frame_is_last(&frame) ||
                             (found && frame.size >= remaining_packet_bits);

  if (is_last_frame) {
    // Frame is a splitted frame
    if (remaining_packet_bits < frame.size) {
      const uint8_t* next_packet =
          GetNextPacket(data, next_packet_index, current_input_packet_count);

      if (!next_packet) {
        // Error path
        // Decoder probably should return error here
        // Not sure what error code should be returned
        data->error_status = 4;
        return looped;
      }
      payload.second = next_packet + kBytesPerPacketHeader;
      payload.second_size = kBytesPerPacketData;
    }
  }

  XELOGAPU(
      "XmaContext {}: Reading Frame {}/{} (size: {}) From Packet "
      "{}/{}",
      id(), frame.index, frame.count,
      frame.size, packet_index,
      current_input_packet_count);

  if (!xe_xma_payload_raw(&payload,
        relative_offset-kBitsPerPacketHeader,frame.size,
        native_.scratch,sizeof(native_.scratch),&frame_span)) {
    data->error_status = 4;
    return looped;
  }

  // Successful raw decoding converts every byte of the retained frame span.
  // No stale/unused tail can be selected when guest channel settings change.
  if (reconfigure && PrepareDecoder(data->sample_rate, bool(data->is_stereo)) < 0) {
    data->input_buffer_read_offset = retry_offset;
    data->input_buffer_0_valid = retry_control & 1;
    data->input_buffer_1_valid = (retry_control >> 1) & 1;
    data->current_buffer = (retry_control >> 2) & 1;
    data->loop_count = (retry_control >> 3) & 255;
    loop_start_skip_pending_ = ((retry_control >> 11) & 1) != 0;
    return looped;
  }
  if (xe_xma_native_decode(&native_,&frame_span,&decoded)) {
    samples[0] = (const uint8_t*)decoded.planes[0];
    samples[1] = (const uint8_t*)decoded.planes[1];
    ConvertFrame(samples,bool(data->is_stereo),raw_frame_);
    current_frame_total_subframes_ = (uint8_t)(4u << data->is_stereo);
    current_frame_remaining_subframes_ = current_frame_total_subframes_;

    // Loop end: limit output to subframes 0..loop_subframe_end.
    if (is_loop_end_frame) {
      loop_frame_output_limit_ = (data->loop_subframe_end + 1)
                                 << data->is_stereo;
      XELOGAPU(
          "XmaContext {}: Loop end frame - limiting output to {} subframes "
          "(loop_subframe_end={})",
          id(), loop_frame_output_limit_, data->loop_subframe_end);
    } else {
      loop_frame_output_limit_ = 0;
    }

    // Loop start: skip leading subframes per loop_subframe_skip.
    // Reducing remaining shifts the read offset forward in Consume().
    if (loop_start_skip_pending_) {
      const uint8_t skip = data->loop_subframe_skip << data->is_stereo;
      if (skip < current_frame_remaining_subframes_) {
        XELOGAPU(
            "XmaContext {}: Loop start - skipping {} leading subframes "
            "(loop_subframe_skip={})",
            id(), skip, data->loop_subframe_skip);
        current_frame_remaining_subframes_ -= skip;
      }
      loop_start_skip_pending_ = false;
    }
  }

  // Compute where to go next.
  if (!is_last_frame) {
    const uint32_t next_frame_offset =
        (data->input_buffer_read_offset + bits_to_copy) % kBitsPerPacket;

    XELOGAPU("XmaContext {}: Index: {}/{} - Next frame offset: {}", id(),
             frame.index, frame.count,
             next_frame_offset);

    data->input_buffer_read_offset =
        (packet_index * kBitsPerPacket) + next_frame_offset;
    return looped;
  }

  const uint8_t* next_packet =
      GetNextPacket(data, next_packet_index, current_input_packet_count);

  if (!next_packet) {
    XELOGAPU(
        "XmaContext {}: Last frame in packet {}, next packet {} unavailable "
        "(end of buffer)",
        id(), packet_index, next_packet_index);
  }

  uint32_t next_input_offset = GetNextPacketReadOffset(
      data, next_packet_index, current_input_packet_count);

  if (next_packet_index >= current_input_packet_count ||
      next_input_offset == kBitsPerPacketHeader) {
    SwapInputBuffer(data);
  }

  if (next_input_offset == kBitsPerPacketHeader) {
    // We're at start of next buffer
    // If it have any frame in this packet decoder should go to first frame in
    // packet If it doesn't have any frame then it should immediatelly go to
    // next packet
    if (data->IsAnyInputBufferValid() &&
        data->GetCurrentInputBufferPacketCount()) {
      next_input_offset = xe_xma_packet_first_frame(
          memory()->TranslatePhysical(data->GetCurrentInputBufferAddress()));

      if (next_input_offset > kMaxFrameSizeinBits) {
        XELOGAPU(
            "XmaContext {}: Next buffer contains no frames in packet! Frame "
            "offset: {}",
            id(), next_input_offset);
        SwapInputBuffer(data);
        return looped;
      }
      XELOGAPU("XmaContext {}: Next buffer first frame starts at: {}", id(),
               next_input_offset);
    }
  }
  data->input_buffer_read_offset = next_input_offset;
  return looped;
}

//  Frame & Packet searching methods

bool XmaContextNew::UpdateLoopStatus(XMA_CONTEXT_DATA* data) {
  if (data->loop_count == 0) {
    return false;
  }

  const uint32_t loop_start = std::max(kBitsPerPacketHeader, data->loop_start);
  const uint32_t loop_end = std::max(kBitsPerPacketHeader, data->loop_end);

  XELOGAPU("XmaContext {}: Looped Data: {} < {} (Start: {}) Remaining: {}",
           id(), data->input_buffer_read_offset, data->loop_end,
           data->loop_start, data->loop_count);

  if (data->input_buffer_read_offset != loop_end) {
    return false;
  }

  data->input_buffer_read_offset = loop_start;
  loop_start_skip_pending_ = true;

  if (data->loop_count != 255) {
    data->loop_count--;
  }
  return true;
}

kPacketHandle XmaContextNew::GetPacketHandle(
    XMA_CONTEXT_DATA* data, uint32_t buffer_index, uint32_t packet_index,
    uint32_t current_input_packet_count) {
  kPacketHandle result{};
  bool is_packet_in_next_buffer = packet_index >= current_input_packet_count;
  if (is_packet_in_next_buffer) {
    buffer_index = buffer_index ^ 1;
    packet_index = packet_index - current_input_packet_count;
  }

  if (!data->IsInputBufferValid(buffer_index)) {
    return result;
  }

  const uint32_t next_buffer_address =
      data->GetInputBufferAddress(buffer_index);
  if (!next_buffer_address) {
    // This should never occur but there is always a chance
    XELOGE(
        "XmaContext {}: the packet is expected to be in the {} buffer, "
        "but the buffer marked valid is null pointer!",
        id(), is_packet_in_next_buffer ? "next" : "current");
    return result;
  }

  const uint32_t next_buffer_packet_count =
      data->GetInputBufferPacketCount(buffer_index);
  if (packet_index >= next_buffer_packet_count) {
    XELOGE(
        "XmaContext {}: the packet is expected to be in the {} buffer, "
        "but the buffer is too short to contain this packet!",
        id(), is_packet_in_next_buffer ? "next" : "current");
    return result;
  }

  result.buffer_index_ = buffer_index;
  result.packet_index_ = packet_index;
  result.is_valid_ = true;
  return result;
}

const uint8_t* XmaContextNew::GetNextPacket(
    XMA_CONTEXT_DATA* data, uint32_t next_packet_index,
    uint32_t current_input_packet_count) {
  kPacketHandle packet_handle =
      GetPacketHandle(data, data->current_buffer, next_packet_index,
                      current_input_packet_count);
  if (!packet_handle.is_valid_) {
    return nullptr;
  }

  const uint32_t next_buffer_address =
      data->GetInputBufferAddress(packet_handle.buffer_index_);
  return memory()->TranslatePhysical(next_buffer_address) +
         packet_handle.packet_index_ * kBytesPerPacket;
}

const uint32_t XmaContextNew::GetNextPacketReadOffset(
    XMA_CONTEXT_DATA* data, uint32_t next_packet_index,
    uint32_t current_input_packet_count) {
  kPacketHandle packet_handle =
      GetPacketHandle(data, data->current_buffer, next_packet_index,
                      current_input_packet_count);
  if (!packet_handle.is_valid_) {
    return kBitsPerPacketHeader;
  }

  const uint32_t next_buffer_address =
      data->GetInputBufferAddress(packet_handle.buffer_index_);
  return xe_xma_next_frame_offset(
      memory()->TranslatePhysical(next_buffer_address),
      packet_handle.packet_index_,
      data->GetInputBufferPacketCount(packet_handle.buffer_index_));
}

uint8_t* XmaContextNew::GetCurrentInputBuffer(XMA_CONTEXT_DATA* data) {
  return memory()->TranslatePhysical(data->GetCurrentInputBufferAddress());
}

void XmaContextNew::FindFrame(xe_xma_frame_info* frame, const uint8_t* packet,
                              uint32_t offset) {
  xe_xma_frame_find(frame, packet, offset);
  if (frame->declared < frame->count) {
    XELOGE(
        "XmaContext {}: XMA2 packet header defines different amount of "
        "frames than internally found! (Header: {} Found: {})",
        id(), frame->declared, frame->count);
  }
}

int XmaContextNew::PrepareDecoder(int sample_rate, bool is_two_channel) {
  return xe_xma_native_configure(&native_,GetSampleRate(sample_rate),is_two_channel ? 2 : 1);
}

void XmaContextNew::StoreContextMerged(const XMA_CONTEXT_DATA& data,
                                       const XMA_CONTEXT_DATA& initial_data,
                                       uint8_t* context_ptr) {
  XMA_CONTEXT_DATA fresh(context_ptr);

  // DWORD 0: decoder owns loop_count, output_buffer_write_offset.
  // Only clear valid flags the decoder actually consumed (was 1, now 0).
  fresh.loop_count = data.loop_count;
  fresh.output_buffer_write_offset = data.output_buffer_write_offset;
  if (initial_data.input_buffer_0_valid && !data.input_buffer_0_valid) {
    fresh.input_buffer_0_valid = 0;
  }
  if (initial_data.input_buffer_1_valid && !data.input_buffer_1_valid) {
    fresh.input_buffer_1_valid = 0;
  }

  // DWORD 1: decoder conditionally clears output_buffer_valid
  if (initial_data.output_buffer_valid && !data.output_buffer_valid) {
    fresh.output_buffer_valid = 0;
  }

  // DWORD 2: decoder owns input_buffer_read_offset, error_status
  fresh.input_buffer_read_offset = data.input_buffer_read_offset;
  fresh.error_status = data.error_status;

  // DWORD 4: decoder owns current_buffer
  fresh.current_buffer = data.current_buffer;

  // DWORD 9 belongs to the guest PCM consumer. Work must preserve its
  // latest read cursor; Clear writes its reset through the separate path.
  // Restoring the decode snapshot here can undo consumption during decode.

  fresh.Store(context_ptr);
}

}  // namespace apu
}  // namespace xe
