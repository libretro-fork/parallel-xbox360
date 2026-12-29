/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/xex_metadata.h"

#include <memory>

#include "libretro/core_file.h"
#include "xenia/base/filesystem.h"

namespace xe {
namespace vfs {

std::optional<uint32_t> ReadXexTitleId(const xe_xex_source& source) {
  xe_xex_metadata parsed;
  if (!xe_xex_parse(&source, &parsed)) {
    return std::nullopt;
  }
  return parsed.title_id;
}

std::optional<uint32_t> ReadXexTitleId(const uint8_t* data, size_t size) {
  if (!data) return std::nullopt;
  xe_xex_source source = {};
  source.context = const_cast<uint8_t*>(data);
  source.size = size;
  source.view = [](void* context, uint64_t offset, size_t) -> const uint8_t* {
    return static_cast<const uint8_t*>(context) + size_t(offset);
  };
  return ReadXexTitleId(source);
}

std::optional<uint32_t> ReadXexTitleId(const std::filesystem::path& path) {
  std::unique_ptr<xe_file, decltype(&xe_file_close)> file(
      xe_file_open(xe::path_to_utf8(path).c_str()), &xe_file_close);
  if (!file) return std::nullopt;
  xe_xex_source source = {};
  source.context = file.get();
  source.size = xe_file_size(file.get());
  source.read = [](void* context, uint64_t offset, void* out, size_t size) {
    return xe_file_read(static_cast<xe_file*>(context), offset, out, size);
  };
  source.view = [](void* context, uint64_t offset, size_t size) {
    return xe_file_view(static_cast<xe_file*>(context), offset, size);
  };
  return ReadXexTitleId(source);
}

}  // namespace vfs
}  // namespace xe
