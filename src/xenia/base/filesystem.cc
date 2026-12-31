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

#if XE_PLATFORM_WIN32
#include "xenia/base/platform_win.h"
#endif

namespace xe {
namespace filesystem {

namespace {

// The whole file read into storage |make| sizes, through the frontend's file
// system (core_file.h): one read, straight into the result.
template <typename Result>
Result ReadAll(const xe::HostPath& path) {
  Result data;
  xe_file* file = xe_file_open(path.c_str());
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

#if XE_PLATFORM_WIN32
xe::HostPath GetExecutablePath() {
  wchar_t buffer[MAX_PATH];
  const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
  return xe::HostPath(xe::to_utf8(
      std::u16string_view(reinterpret_cast<const char16_t*>(buffer), length)));
}
#endif

std::string ReadAllText(const xe::HostPath& path) {
  return ReadAll<std::string>(path);
}

bool WriteAllBytes(const xe::HostPath& path, const void* data, size_t size) {
  return filestream_write_file(path.c_str(), data, int64_t(size));
}

}  // namespace filesystem
}  // namespace xe
