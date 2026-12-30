/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/devices/host_path_entry.h"

#include <algorithm>

#include "libretro/core_host_file.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/mapped_memory.h"
#include "xenia/base/math.h"
#include "xenia/base/string.h"
#include "xenia/base/utf8.h"
#include "xenia/vfs/device.h"
#include "xenia/vfs/devices/host_path_device.h"
#include "xenia/vfs/devices/host_path_file.h"

namespace xe {
namespace vfs {

HostPathEntry::HostPathEntry(Device* device, Entry* parent,
                             const std::string_view path)
    : Entry(device, parent, path) {}

HostPathEntry::~HostPathEntry() { CutToSize(); }

void HostPathEntry::AppendToHostPath(std::string& host_path,
                                     const std::string_view path) {
  if (path.empty()) {
    return;
  }
  if (!host_path.empty() && host_path.back() != '/' &&
      host_path.back() != char(kPathSeparator)) {
    host_path.push_back(char(kPathSeparator));
  }
  const size_t start = host_path.size();
  host_path.append(path);
#if !XE_PLATFORM_WIN32
  std::replace(host_path.begin() + start, host_path.end(),
               char(kGuestPathSeparator), char(kPathSeparator));
#endif
}

std::string HostPathEntry::HostNamePath() const {
  const std::string& root = static_cast<HostPathDevice*>(device_)->host_path();
  std::string result;
  result.reserve(root.size() + path().size() + payload_.size() + 2);
  result = root;
  AppendToHostPath(result, path());
  return result;
}

std::string HostPathEntry::host_path() const {
  std::string result = HostNamePath();
  AppendToHostPath(result, payload_);
  return result;
}

HostPathEntry* HostPathEntry::Create(Device* device, Entry* parent,
                                     const std::string_view name,
                                     const xe_file_facts& facts) {
  const ChildPath path(parent, name);
  auto entry = new HostPathEntry(device, parent, path);

  entry->create_timestamp_ = facts.created;
  entry->access_timestamp_ = facts.accessed;
  entry->write_timestamp_ = facts.written;
  if (facts.directory) {
    entry->attributes_ = kFileAttributeDirectory;
  } else {
    entry->attributes_ = kFileAttributeNormal;
    if (device->is_read_only()) {
      entry->attributes_ |= kFileAttributeReadOnly;
    }
    entry->size_ = size_t(facts.size);
    entry->allocation_size_ =
        xe::round_up(entry->size_, device->bytes_per_sector());
  }
  return entry;
}

X_STATUS HostPathEntry::Open(uint32_t desired_access, File** out_file) {
  if (is_read_only() && (desired_access & (FileAccess::kFileWriteData |
                                           FileAccess::kFileAppendData))) {
    XELOGE("Attempting to open file for write access on read-only device");
    return X_STATUS_ACCESS_DENIED;
  }
  // A title sets a file's times through any handle, one to read from too.
  uint32_t host_access = desired_access & ~FileAccess::kFileWriteAttributes;
  if (!is_read_only()) {
    host_access |= FileAccess::kFileWriteAttributes;
  }
  xe_host_file file;
  if (!xe_host_file_open(&file, host_path().c_str(), host_access)) {
    // TODO(benvanik): pick correct response.
    return X_STATUS_NO_SUCH_FILE;
  }
  *out_file = new HostPathFile(desired_access, this, file);
  return X_STATUS_SUCCESS;
}

std::unique_ptr<MappedMemory> HostPathEntry::OpenMapped(MappedMemory::Mode mode,
                                                        size_t offset,
                                                        size_t length) {
  return MappedMemory::Open(xe::to_path(std::string_view(host_path())), mode,
                            offset, length);
}

std::unique_ptr<Entry> HostPathEntry::CreateEntryInternal(
    const std::string_view name, uint32_t attributes) {
  std::string full_path = host_path();
  AppendToHostPath(full_path, name);
  const bool made = (attributes & kFileAttributeDirectory)
                        ? xe_host_make_directory(full_path.c_str(), nullptr)
                        : xe_host_make_file(full_path.c_str());
  xe_file_facts facts;
  if (!made || !xe_file_facts_read(full_path.c_str(), &facts)) {
    return nullptr;
  }
  return std::unique_ptr<Entry>(
      HostPathEntry::Create(device_, this, name, facts));
}

bool HostPathEntry::DeleteEntryInternal(Entry* entry) {
  std::string full_path = host_path();
  AppendToHostPath(full_path, entry->name());
  const bool gone = (entry->attributes() & kFileAttributeDirectory)
                        ? xe_host_remove_directory(full_path.c_str())
                        : xe_host_remove_file(full_path.c_str());
  if (!gone) {
    XELOGE("{}: the host does not remove {}", __func__, full_path);
  }
  return gone;
}

bool HostPathEntry::RenameEntryInternal(Entry* parent,
                                        const std::string_view name) {
  if (is_read_only()) {
    return false;
  }
  // A content package shown as its one file is that file's directory.
  const std::string from = HostNamePath();
  std::string to = static_cast<HostPathEntry*>(parent)->host_path();
  AppendToHostPath(to, name);
  if (!xe_host_rename(from.c_str(), to.c_str())) {
    XELOGE("Failed to rename '{}' to '{}'", from, to);
    return false;
  }
  return true;
}

void HostPathEntry::update() {
  xe_file_facts facts;
  if (!xe_file_facts_read(host_path().c_str(), &facts)) {
    return;
  }
  // Creation time never changes, and posix reports st_ctime here, which
  // moves on every write.
  access_timestamp_ = facts.accessed;
  write_timestamp_ = facts.written;
  // A synthesized size, such as a collapsed package container, must stand.
  if (!facts.directory && payload_.empty() && !overwritten_) {
    size_ = size_t(facts.size);
    allocation_size_ = xe::round_up(size_, device()->bytes_per_sector());
  }
}

bool HostPathEntry::IsGone() const {
  return !xe_host_exists(host_path().c_str());
}

bool HostPathEntry::Overwrite() {
  auto global_lock = global_critical_region_.Acquire();
  if (is_read_only() || (attributes_ & kFileAttributeDirectory) ||
      !payload_.empty()) {
    return false;
  }
  if (open_files()) {
    // Somebody reads or writes it: the bytes go now.
    if (!xe_host_resize(host_path().c_str(), 0)) {
      return false;
    }
  } else {
    overwritten_ = true;
  }
  SetSize(0);
  return true;
}

void HostPathEntry::SetSize(size_t size) {
  auto global_lock = global_critical_region_.Acquire();
  written_ = true;
  if (!payload_.empty()) {
    return;
  }
  size_ = size;
  allocation_size_ = xe::round_up(size, device()->bytes_per_sector());
}

void HostPathEntry::Written(size_t end) {
  auto global_lock = global_critical_region_.Acquire();
  written_ = true;
  if (end > size_) {
    SetSize(end);
  }
}

void HostPathEntry::TimesSet(uint64_t create, uint64_t access,
                             uint64_t write) {
  auto global_lock = global_critical_region_.Acquire();
  // update() reads the others from the host again; this one it cannot.
  if (create) {
    create_timestamp_ = create;
  }
  if (access) {
    access_timestamp_ = access;
  }
  if (write) {
    write_timestamp_ = write;
  }
}

void HostPathEntry::CutToSize() {
  if (!overwritten_) {
    return;
  }
  overwritten_ = false;
  const std::string path = host_path();
  xe_file_facts facts;
  if (xe_file_facts_read(path.c_str(), &facts) && !facts.directory &&
      facts.size != size_ && !xe_host_resize(path.c_str(), size_)) {
    XELOGE("{}: Cannot cut {} to its size", __func__, path);
  }
}

void HostPathEntry::Closed() {
  CutToSize();
  if (written_) {
    // Its write time, for a listing of the directory.
    written_ = false;
    update();
  }
}

bool HostPathEntry::IsEmptyFolder() const {
  const int empty = xe_host_directory_empty(host_path().c_str());
  return empty < 0 ? Entry::IsEmptyFolder() : empty != 0;
}

}  // namespace vfs
}  // namespace xe
