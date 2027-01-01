/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/devices/host_path_file.h"

#include "libretro/core_file_time.h"
#include "xenia/base/mutex.h"
#include "xenia/vfs/devices/host_path_entry.h"

namespace xe {
namespace vfs {

HostPathFile::HostPathFile(uint32_t file_access, HostPathEntry* entry,
                           const xe_host_file& host)
    : File(file_access, entry), host_(host) {}

HostPathFile::~HostPathFile() = default;

void HostPathFile::Destroy() {
  Entry* const entry = entry_;
#if XE_PLATFORM_WIN32
  // The host's handle goes first: Windows keeps a deleted name until then,
  // and closing one can take a while.
  xe_host_file_close(&host_);
#else
  // And here last: the host frees what a deleted file had with its last
  // handle, which takes long for a large one.
  xe_host_file host = host_;
#endif
  {
    auto global_lock = xe::global_critical_region::AcquireDirect();
    delete this;
    entry->FilesClosed();
  }
#if !XE_PLATFORM_WIN32
  xe_host_file_close(&host);
#endif
}

X_STATUS HostPathFile::ReadSync(std::span<uint8_t> buffer, size_t byte_offset,
                                size_t* out_bytes_read) {
  if (!(file_access_ &
        (FileAccess::kGenericRead | FileAccess::kFileReadData))) {
    return X_STATUS_ACCESS_DENIED;
  }

  const size_t length = static_cast<HostPathEntry*>(entry_)->ReadableBytes(
      byte_offset, buffer.size());
  if (!length && !buffer.empty()) {
    *out_bytes_read = 0;
    return X_STATUS_END_OF_FILE;
  }
  if (xe_host_file_read(&host_, byte_offset, buffer.data(), length,
                        out_bytes_read)) {
    return X_STATUS_SUCCESS;
  } else {
    return X_STATUS_END_OF_FILE;
  }
}

X_STATUS HostPathFile::WriteSync(std::span<const uint8_t> buffer,
                                 size_t byte_offset,
                                 size_t* out_bytes_written) {
  if (!(file_access_ & (FileAccess::kGenericWrite | FileAccess::kFileWriteData |
                        FileAccess::kFileAppendData))) {
    return X_STATUS_ACCESS_DENIED;
  }

  if (xe_host_file_write(&host_, byte_offset, buffer.data(), buffer.size(),
                         out_bytes_written)) {
    static_cast<HostPathEntry*>(entry_)->Written(byte_offset +
                                                 *out_bytes_written);
    return X_STATUS_SUCCESS;
  } else {
    return X_STATUS_END_OF_FILE;
  }
}

X_STATUS HostPathFile::SetLength(size_t length) {
  if (!(file_access_ &
        (FileAccess::kGenericWrite | FileAccess::kFileWriteData))) {
    return X_STATUS_ACCESS_DENIED;
  }

  if (xe_host_file_set_length(&host_, length)) {
    static_cast<HostPathEntry*>(entry_)->SetSize(length);
    return X_STATUS_SUCCESS;
  } else {
    return X_STATUS_END_OF_FILE;
  }
}

X_STATUS HostPathFile::SetTimes(uint64_t create, uint64_t access,
                                uint64_t write) {
  if (entry_->is_read_only()) {
    return X_STATUS_ACCESS_DENIED;
  }
  create = xe_file_time_kept(create);
  access = xe_file_time_kept(access);
  write = xe_file_time_kept(write);
  // Through this handle: a host can stamp a file when one that wrote closes.
  if (!xe_host_file_set_times(&host_, create, access, write)) {
    return X_STATUS_UNSUCCESSFUL;
  }
  static_cast<HostPathEntry*>(entry_)->TimesSet(create, access, write);
  return X_STATUS_SUCCESS;
}

}  // namespace vfs
}  // namespace xe
