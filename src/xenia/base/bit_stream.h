/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_BIT_STREAM_H_
#define XENIA_BASE_BIT_STREAM_H_

#include <cstddef>
#include <cstdint>

#include "libretro/core_bit_stream.h"

namespace xe {

// The reads are the C module's (core_bit_stream.h).
class BitStream {
 public:
  BitStream(uint8_t* buffer, size_t size_in_bits) {
    xe_bit_stream_init(&stream_, buffer, size_in_bits);
  }

  const uint8_t* buffer() const { return stream_.buffer; }
  uint8_t* buffer() { return stream_.buffer; }
  size_t offset_bits() const { return stream_.offset_bits; }
  size_t size_bits() const { return stream_.size_bits; }

  void Advance(size_t num_bits) { xe_bit_stream_advance(&stream_, num_bits); }
  void SetOffset(size_t offset_bits) {
    xe_bit_stream_set_offset(&stream_, offset_bits);
  }
  size_t BitsRemaining() const { return xe_bit_stream_remaining(&stream_); }
  bool IsOffsetValid(size_t num_bits) const {
    return xe_bit_stream_offset_valid(&stream_, num_bits) != 0;
  }

  // Note: num_bits MUST be in the range 0-57 (inclusive)
  uint64_t Peek(size_t num_bits) const {
    return xe_bit_stream_peek(&stream_, num_bits);
  }
  uint64_t Read(size_t num_bits) {
    return xe_bit_stream_read(&stream_, num_bits);
  }

  size_t Copy(uint8_t* dest_buffer, size_t num_bits) {
    return xe_bit_stream_copy(&stream_, dest_buffer, num_bits);
  }

 private:
  xe_bit_stream stream_;
};

}  // namespace xe

#endif  // XENIA_BASE_BIT_STREAM_H_
