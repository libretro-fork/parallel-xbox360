/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/mapped_memory.h"

#include "libretro/core_mapped_file.h"
#include "xenia/base/logging.h"

namespace xe {

namespace {

class MappedFile final : public MappedMemory {
 public:
  explicit MappedFile(const xe_mapped_file& file)
      : MappedMemory(file.data, file.size), file_(file) {}
  ~MappedFile() override { xe_mapped_file_close(&file_, 0); }

  void Close(uint64_t truncate_size) override {
    if (!xe_mapped_file_close(&file_, truncate_size)) {
      XELOGE("Could not cut a mapped file to {} bytes", truncate_size);
    }
    data_ = nullptr;
  }
  void Flush() override { xe_mapped_file_flush(&file_); }

 private:
  xe_mapped_file file_;
};

}  // namespace

std::unique_ptr<MappedMemory> MappedMemory::Open(const xe::HostPath& path,
                                                 Mode mode, size_t offset,
                                                 size_t length) {
  xe_mapped_file file;
  if (!xe_mapped_file_open(&file, path.c_str(), mode == Mode::kReadWrite,
                           offset, length)) {
    return nullptr;
  }
  return std::make_unique<MappedFile>(file);
}

}  // namespace xe
