/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_FILESYSTEM_H_
#define XENIA_BASE_FILESYSTEM_H_

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "libretro/core_dir_list.h"
#include "xenia/base/platform.h"
#include "xenia/base/string.h"

namespace xe {

std::string path_to_utf8(const std::filesystem::path& path);
std::u16string path_to_utf16(const std::filesystem::path& path);
std::filesystem::path to_path(const std::string_view source);
std::filesystem::path to_path(const std::u16string_view source);

namespace filesystem {

#if XE_PLATFORM_WIN32
// Where the program is that the core runs in.
std::filesystem::path GetExecutablePath();
#endif

// Reads the entire file at the given path as a text string (binary mode; the
// caller gets any \r bytes verbatim). Returns an empty string on open failure
// or for empty files.
std::string ReadAllText(const std::filesystem::path& path);

// Replaces the file with |size| bytes, through the frontend's file system
// like the reads. False if it could not all be written.
bool WriteAllBytes(const std::filesystem::path& path, const void* data,
                   size_t size);
inline bool WriteAllText(const std::filesystem::path& path,
                         const std::string_view text) {
  return WriteAllBytes(path, text.data(), text.size());
}

struct FileAccess {
  // Implies kFileReadData.
  static constexpr uint32_t kGenericRead = 0x80000000;
  // Implies kFileWriteData.
  static constexpr uint32_t kGenericWrite = 0x40000000;
  static constexpr uint32_t kGenericExecute = 0x20000000;
  static constexpr uint32_t kGenericAll = 0x10000000;
  static constexpr uint32_t kFileReadData = 0x00000001;
  static constexpr uint32_t kFileWriteData = 0x00000002;
  static constexpr uint32_t kFileAppendData = 0x00000004;
  static constexpr uint32_t kFileWriteAttributes = 0x00000100;
};

// What is in a directory (core_dir_list.h). Empty if it is not there.
class DirectoryList {
 public:
  explicit DirectoryList(const std::filesystem::path& path)
      : DirectoryList(xe::path_to_utf8(path).c_str()) {}
  // In UTF-8.
  explicit DirectoryList(const char* path) { xe_dir_list_read(&list_, path); }
  ~DirectoryList() { xe_dir_list_free(&list_); }
  DirectoryList(const DirectoryList&) = delete;
  DirectoryList& operator=(const DirectoryList&) = delete;

  const xe_dir_item* begin() const { return list_.items; }
  const xe_dir_item* end() const { return list_.items + list_.count; }

 private:
  xe_dir_list list_;
};

#if XE_PLATFORM_ANDROID
void AndroidInitialize();
void AndroidShutdown();
bool IsAndroidContentUri(const std::string_view source);
int OpenAndroidContentFileDescriptor(const std::string_view uri,
                                     const char* mode);
#endif  // XE_PLATFORM_ANDROID

}  // namespace filesystem
}  // namespace xe

#endif  // XENIA_BASE_FILESYSTEM_H_
