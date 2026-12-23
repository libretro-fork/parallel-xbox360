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

std::vector<uint8_t> ReadAllBytes(const std::filesystem::path& path) {
  return ReadAll<std::vector<uint8_t>>(path);
}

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
    if (!std::filesystem::exists(parent_path)) {
      return std::filesystem::create_directories(parent_path);
    }
  }
  return true;
}

std::error_code CreateFolder(const std::filesystem::path& path) {
  if (std::filesystem::exists(path)) {
    return {};
  }

  std::error_code ec;
  if (std::filesystem::create_directories(path, ec)) {
    return {};
  }

  return ec;
}

// Host listing order is not portable, ntfs collates while ext4 hands back
// hash order, so a directory would enumerate differently per platform. Collate
// on the uppercased name to match ntfs, keeping windows behavior untouched.
// Not console accurate, an stfs package enumerates in slot order, i.e. creation
// order, which host filesystems cannot reproduce since creation time does not
// survive copies on windows and moves on write on posix.
static bool CollatesBefore(const FileInfo& left, const FileInfo& right) {
  return xe::utf8::upper_ascii(xe::path_to_utf8(left.name)) <
         xe::utf8::upper_ascii(xe::path_to_utf8(right.name));
}

std::vector<FileInfo> ListFiles(const std::filesystem::path& path) {
  std::vector<FileInfo> files = internal::ListFilesUnsorted(path);
  std::ranges::sort(files, CollatesBefore);
  return files;
}

std::vector<FileInfo> ListDirectories(const std::filesystem::path& path) {
  std::vector<FileInfo> files = ListFiles(path);
  std::vector<FileInfo> directories = {};

  std::ranges::copy_if(std::as_const(files), std::back_inserter(directories),
                       [](const FileInfo& file) {
                         return file.type == FileInfo::Type::kDirectory;
                       });

  return directories;
}

}  // namespace filesystem
}  // namespace xe
