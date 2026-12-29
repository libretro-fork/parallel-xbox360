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

// Get executable path.
std::filesystem::path GetExecutablePath();

// Get executable folder.
std::filesystem::path GetExecutableFolder();

// Get user folder.
std::filesystem::path GetUserFolder();

// Creates the parent folder of the specified path if needed.
// This can be used to ensure the destination path for a new file exists before
// attempting to create it.
bool CreateParentFolder(const std::filesystem::path& path);

// Creates folder on specified path.
// If folder already exists it returns success (no error).
std::error_code CreateFolder(const std::filesystem::path& path);

// Creates an empty file at the given path, overwriting if it exists.
bool CreateEmptyFile(const std::filesystem::path& path);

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

// Opens the file at the given path with the specified mode.
// This behaves like fopen and the returned handle can be used with stdio.
FILE* OpenFile(const std::filesystem::path& path, const std::string_view mode);

// Wrapper for the 64-bit version of fseek, returns true on success.
bool Seek(FILE* file, int64_t offset, int origin);

// Wrapper for the 64-bit version of ftell, returns a positive value on success.
int64_t Tell(FILE* file);

// Reduces the size of a stdio file opened for writing. The file pointer is
// clamped. If this returns false, the size of the file and the file pointer are
// undefined.
bool TruncateStdioFile(FILE* file, uint64_t length);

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

class FileHandle {
 public:
  // Opens the file, failing if it doesn't exist.
  // The desired_access bitmask denotes the permissions on the file.
  static std::unique_ptr<FileHandle> OpenExisting(
      const std::filesystem::path& path, uint32_t desired_access);

  virtual ~FileHandle() = default;

  const std::filesystem::path& path() const { return path_; }

  // Reads the requested number of bytes from the file starting at the given
  // offset. The total number of bytes read is returned only if the complete
  // read succeeds.
  virtual bool Read(size_t file_offset, void* buffer, size_t buffer_length,
                    size_t* out_bytes_read) = 0;

  // Writes the given buffer to the file starting at the given offset.
  // The total number of bytes written is returned only if the complete
  // write succeeds.
  virtual bool Write(size_t file_offset, const void* buffer,
                     size_t buffer_length, size_t* out_bytes_written) = 0;

  // Set length of the file in bytes.
  virtual bool SetLength(size_t length) = 0;

  // Sets the times (FILETIME) that are not 0.
  virtual bool SetTimes(uint64_t create, uint64_t access, uint64_t write) = 0;

  // Flushes any pending write buffers to the underlying filesystem.
  virtual void Flush() = 0;

 protected:
  explicit FileHandle(const std::filesystem::path& path) : path_(path) {}

  std::filesystem::path path_;
};

// What is in a directory (core_dir_list.h). Empty if it is not there.
class DirectoryList {
 public:
  explicit DirectoryList(const std::filesystem::path& path) {
    xe_dir_list_read(&list_, xe::path_to_utf8(path).c_str());
  }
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
