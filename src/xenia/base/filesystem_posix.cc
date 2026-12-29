/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "libretro/core_file_time.h"
#include "xenia/base/assert.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/xbox.h"

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <cstring>
#if XE_PLATFORM_MAC
#include <limits.h>
#include <mach-o/dyld.h>
#endif

namespace xe {

std::string path_to_utf8(const std::filesystem::path& path) {
  return path.string();
}

std::u16string path_to_utf16(const std::filesystem::path& path) {
  return xe::to_utf16(path.string());
}

std::filesystem::path to_path(const std::string_view source) { return source; }

std::filesystem::path to_path(const std::u16string_view source) {
  return xe::to_utf8(source);
}

namespace filesystem {

std::filesystem::path GetExecutablePath() {
#if XE_PLATFORM_MAC
  char path[PATH_MAX];
  uint32_t size = sizeof(path);
  if (_NSGetExecutablePath(path, &size) == 0) {
    char real_path[PATH_MAX];
    if (realpath(path, real_path)) {
      return std::string(real_path);
    }
    return std::string(path);
  }
  return std::string();
#else
  char buff[FILENAME_MAX] = "";
  ssize_t len = readlink("/proc/self/exe", buff, sizeof(buff) - 1);
  if (len != -1) {
    buff[len] = '\0';
    return std::string(buff);
  }
  return std::string();
#endif
}

std::filesystem::path GetExecutableFolder() {
  // When running from an AppImage use the AppImage directory instead of
  // the temporary mount point
  if (const char* appimage_path = std::getenv("APPIMAGE")) {
    return std::filesystem::path(appimage_path).parent_path();
  }
  return GetExecutablePath().parent_path();
}

std::filesystem::path GetUserFolder() {
  // get preferred data home
  char* home = std::getenv("XDG_DATA_HOME");
  if (home) {
    return std::string(home);
  }

  // if XDG_DATA_HOME not set, fallback to HOME directory
  home = std::getenv("HOME");

  // if HOME not set, fall back to this
  if (home == NULL) {
    struct passwd pw1;
    struct passwd* pw = nullptr;
    char buf[4096];  // could potentionally lower this
    // getpwuid_r returns 0 with a null result for "no entry".
    if (getpwuid_r(getuid(), &pw1, buf, sizeof(buf), &pw) != 0 || !pw) {
      XELOGW(
          "GetUserFolder: no HOME and no passwd entry; using the current "
          "directory");
      return std::filesystem::current_path() / ".local" / "share";
    }
    home = pw->pw_dir;
  }

  return std::filesystem::path(home) / ".local" / "share";
}

FILE* OpenFile(const std::filesystem::path& path, const std::string_view mode) {
  return fopen(path.c_str(), std::string(mode).c_str());
}

bool Seek(FILE* file, int64_t offset, int origin) {
  return fseeko(file, offset, origin) == 0;
}

int64_t Tell(FILE* file) { return int64_t(ftello(file)); }

bool TruncateStdioFile(FILE* file, uint64_t length) {
  if (fflush(file)) {
    return false;
  }
  int64_t position = Tell(file);
  if (position < 0) {
    return false;
  }
  if (ftruncate(fileno(file), length)) {
    return false;
  }
  if (uint64_t(position) > length) {
    if (!Seek(file, 0, SEEK_END)) {
      return false;
    }
  }
  return true;
}

bool CreateEmptyFile(const std::filesystem::path& path) {
  int file = creat(path.c_str(), 0774);
  if (file >= 0) {
    close(file);
    return true;
  }
  return false;
}

class PosixFileHandle : public FileHandle {
 public:
  PosixFileHandle(std::filesystem::path path, int handle, bool append_only)
      : FileHandle(std::move(path)),
        handle_(handle),
        append_only_(append_only) {}
  ~PosixFileHandle() override {
    close(handle_);
    handle_ = -1;
  }
  bool Read(size_t file_offset, void* buffer, size_t buffer_length,
            size_t* out_bytes_read) override {
    // A host may give less than there is at once.
    size_t done = 0;
    while (done < buffer_length) {
      const ssize_t out = pread(handle_, static_cast<char*>(buffer) + done,
                                buffer_length - done, file_offset + done);
      if (out > 0) {
        done += size_t(out);
      } else if (!out || errno != EINTR) {
        break;
      }
    }
    *out_bytes_read = done;
    // Nothing to read is the end of the file, as it is on Windows.
    return done || !buffer_length;
  }
  bool Write(size_t file_offset, const void* buffer, size_t buffer_length,
             size_t* out_bytes_written) override {
    size_t done = 0;
    while (done < buffer_length) {
      const char* const data = static_cast<const char*>(buffer) + done;
      const size_t left = buffer_length - done;
      const ssize_t out = append_only_
                              ? write(handle_, data, left)
                              : pwrite(handle_, data, left, file_offset + done);
      if (out > 0) {
        done += size_t(out);
      } else if (!out || errno != EINTR) {
        break;
      }
    }
    *out_bytes_written = done;
    return done || !buffer_length;
  }
  bool SetLength(size_t length) override {
    return ftruncate(handle_, length) >= 0 ? true : false;
  }
  bool SetTimes(uint64_t, uint64_t access, uint64_t write) override {
    // No creation time here that could be set.
    const uint64_t times[2] = {access, write};
    timespec values[2];
    for (int i = 0; i < 2; ++i) {
      uint32_t nanoseconds;
      values[i].tv_sec =
          static_cast<time_t>(xe_file_time_to_unix(times[i], &nanoseconds));
      values[i].tv_nsec =
          times[i] ? static_cast<long>(nanoseconds) : UTIME_OMIT;
    }
    return futimens(handle_, values) == 0;
  }
  void Flush() override { fsync(handle_); }

 private:
  int handle_ = -1;
  bool append_only_ = false;
};

std::unique_ptr<FileHandle> FileHandle::OpenExisting(
    const std::filesystem::path& path, uint32_t desired_access) {
  // O_RDONLY/O_WRONLY/O_RDWR are a 2-bit access mode, not OR-able flags.
  // Reduce to read/write intent, then pick the mode. kGenericExecute has no
  // POSIX open equivalent and falls back to read.
  const bool wants_read =
      desired_access & (FileAccess::kGenericRead | FileAccess::kFileReadData |
                        FileAccess::kGenericExecute | FileAccess::kGenericAll);
  const bool wants_write =
      desired_access & (FileAccess::kGenericWrite | FileAccess::kFileWriteData |
                        FileAccess::kFileAppendData | FileAccess::kGenericAll);
  int open_access;
  if (wants_read && wants_write) {
    open_access = O_RDWR;
  } else if (wants_write) {
    open_access = O_WRONLY;
  } else {
    open_access = O_RDONLY;
  }
  // pwrite(2) ignores the offset on an O_APPEND descriptor.
  const bool append_only = (desired_access & FileAccess::kFileAppendData) &&
                           !(desired_access & (FileAccess::kGenericWrite |
                                               FileAccess::kFileWriteData |
                                               FileAccess::kGenericAll));
  if (append_only) {
    open_access |= O_APPEND;
  }
  int handle = open(path.c_str(), open_access);
  if (handle == -1 && errno == EISDIR) {
    // A directory's handle may have write access, to delete it or make files
    // in it.
    handle = open(path.c_str(), O_RDONLY);
  }
  if (handle == -1) {
    // TODO(benvanik): pick correct response.
    return nullptr;
  }
  return std::make_unique<PosixFileHandle>(path, handle, append_only);
}

}  // namespace filesystem
}  // namespace xe
