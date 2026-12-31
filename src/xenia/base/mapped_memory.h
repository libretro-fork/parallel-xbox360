/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_MAPPED_MEMORY_H_
#define XENIA_BASE_MAPPED_MEMORY_H_

#include <memory>
#include "libretro/core_file_span.h"

#include "xenia/base/host_path.h"

namespace xe {

class MappedMemory {
 public:
  enum class Mode {
    kRead,
    kReadWrite,
  };

  static std::unique_ptr<MappedMemory> Open(const xe::HostPath& path, Mode mode,
                                            size_t offset = 0,
                                            size_t length = 0);

  MappedMemory() : data_(nullptr), size_(0) {}
  MappedMemory(void* data, size_t size) : data_(data), size_(size) {}
  MappedMemory(const MappedMemory& mapped_memory) = delete;
  MappedMemory& operator=(const MappedMemory& mapped_memory) = delete;
  MappedMemory(MappedMemory&& mapped_memory) = delete;
  MappedMemory& operator=(MappedMemory&& mapped_memory) = delete;
  virtual ~MappedMemory() = default;

  // The mapping is still backed by the object the slice was created from, a
  // slice is not owning.
  std::unique_ptr<MappedMemory> Slice(size_t offset, size_t length) {
    if (!xe_file_span_range(size_, 0, offset, length, nullptr) ||
        (!data_ && (offset || length))) return nullptr;
    return std::unique_ptr<MappedMemory>(
        new MappedMemory(data_ ? data() + offset : nullptr, length));
  }

  uint8_t* data() const { return reinterpret_cast<uint8_t*>(data_); }
  size_t size() const { return size_; }

  // Close, and optionally truncate file to size
  virtual void Close(uint64_t truncate_size = 0) {}
  virtual void Flush() {}

 protected:
  void* data_;
  size_t size_;
};

}  // namespace xe

#endif  // XENIA_BASE_MAPPED_MEMORY_H_
