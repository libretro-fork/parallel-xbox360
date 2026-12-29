/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <streams/file_stream.h>

#include "libretro/core_file.h"
#include "xenia/base/filesystem.h"

#include <algorithm>
#include <ios>
#include <utility>

#include "xenia/base/string_util.h"
#include "xenia/base/utf8.h"

namespace xe {
namespace filesystem {

namespace {

// The whole file read into storage |make| sizes, through the frontend's file
// system (core_file.h): one read, straight into the result.
template <typename Result>
Result ReadAll(const std::filesystem::path& path) {
  Result data;
  xe_file* file = xe_file_open(xe::path_to_utf8(path).c_str());
  if (!file) {
    return data;
  }
  const uint64_t size = xe_file_size(file);
  if (size && size <= SIZE_MAX) {
    data.resize(size_t(size));
    if (!xe_file_read(file, 0, data.data(), data.size())) {
      data.clear();
    }
  }
  xe_file_close(file);
  return data;
}

}  // namespace
std::string ReadAllText(const std::filesystem::path& path) {
  return ReadAll<std::string>(path);
}

bool WriteAllBytes(const std::filesystem::path& path, const void* data,
                   size_t size) {
  return filestream_write_file(xe::path_to_utf8(path).c_str(), data,
                               int64_t(size));
}

bool CreateParentFolder(const std::filesystem::path& path) {
  if (path.has_parent_path()) {
    auto parent_path = path.parent_path();
    std::error_code ec;
    if (!std::filesystem::exists(parent_path, ec)) {
      return std::filesystem::create_directories(parent_path, ec);
    }
  }
  return true;
}

std::error_code CreateFolder(const std::filesystem::path& path) {
  std::error_code ec;
  if (std::filesystem::exists(path, ec)) {
    return {};
  }

  if (std::filesystem::create_directories(path, ec)) {
    return {};
  }

  return ec;
}

}  // namespace filesystem
}  // namespace xe
