/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/string_buffer.h"

#include <cstring>

namespace xe {

// The first block is asked for here, in one place, where a test can count it
// (XE_STRING_BUFFER_ALLOCATE).
StringBuffer::StringBuffer(size_t initial_capacity) {
  xe_string_buffer_init(&buffer_, initial_capacity);
}

StringBuffer::~StringBuffer() { xe_string_buffer_close(&buffer_); }

void StringBuffer::Append(const char* value) {
  xe_string_buffer_append(&buffer_, value, std::strlen(value));
}

}  // namespace xe
