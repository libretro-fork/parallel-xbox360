/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_STRING_BUFFER_H_
#define XENIA_BASE_STRING_BUFFER_H_

#include <cstdint>
#include <string>

#include "third_party/fmt/include/fmt/format.h"

#include "libretro/core_string_buffer.h"

namespace xe {

// Text built in one block (core_string_buffer.h). An addition there is no
// memory for is dropped, and failed() says so.
class StringBuffer {
 public:
  explicit StringBuffer(size_t initial_capacity = 0);
  ~StringBuffer();

  StringBuffer(const StringBuffer&) = delete;
  StringBuffer& operator=(const StringBuffer&) = delete;

  // Never null: empty text when there is no block.
  char* buffer() const {
    return buffer_.data ? buffer_.data : const_cast<char*>("");
  }
  size_t length() const { return buffer_.length; }
  bool failed() const { return buffer_.failed != 0; }

  void Reset() { xe_string_buffer_reset(&buffer_); }

  void Append(char c) { xe_string_buffer_append(&buffer_, &c, 1); }
  void Append(char c, size_t count) {
    xe_string_buffer_fill(&buffer_, c, count);
  }
  void Append(const char* value);
  void Append(const std::string_view value) {
    xe_string_buffer_append(&buffer_, value.data(), value.size());
  }

  // Formats into the text itself: no string is made on the way, and the
  // formatting is done a second time only when the text had to grow for it.
  template <typename... Args>
  void AppendFormat(const char* format, const Args&... args) {
    size_t room = xe_string_buffer_room(&buffer_);
    if (!room) {
      if (!xe_string_buffer_reserve(&buffer_, 1)) {
        return;
      }
      room = xe_string_buffer_room(&buffer_);
    }
    size_t size = fmt::format_to_n(buffer_.data + buffer_.length, room,
                                   fmt::runtime(format), args...)
                      .size;
    if (size > room) {
      char* out = xe_string_buffer_reserve(&buffer_, size);
      if (!out) {
        // What the first pass wrote is past the end, and so not there.
        buffer_.data[buffer_.length] = 0;
        return;
      }
      size = fmt::format_to_n(out, size, fmt::runtime(format), args...).size;
    }
    xe_string_buffer_commit(&buffer_, size);
  }

  void AppendHexUInt64(uint64_t value) {
    xe_string_buffer_append_hex(&buffer_, value, 16, 0);
  }
  void AppendHexUInt32(uint32_t value) {
    xe_string_buffer_append_hex(&buffer_, value, 8, 0);
  }
  void AppendParenthesizedHexUInt32(uint32_t value) {
    xe_string_buffer_append_hex(&buffer_, value, 8, 1);
  }
  void AppendParenthesizedHexUInt64(uint64_t value) {
    xe_string_buffer_append_hex(&buffer_, value, 16, 1);
  }

  void AppendBytes(const uint8_t* buffer, size_t length) {
    xe_string_buffer_append(&buffer_, buffer, length);
  }

  std::string to_string() const {
    return std::string(buffer(), buffer_.length);
  }
  std::string_view to_string_view() const {
    return std::string_view(buffer(), buffer_.length);
  }

 private:
  xe_string_buffer buffer_;
};

}  // namespace xe

#endif  // XENIA_BASE_STRING_BUFFER_H_
