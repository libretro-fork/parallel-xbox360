/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/devices/host_path_entry.h"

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
                             const std::string_view path,
                             const std::filesystem::path& host_path)
    : Entry(device, parent, path), host_path_(host_path.native()) {}

HostPathEntry::~HostPathEntry() { CutToSize(); }

HostPathEntry* HostPathEntry::Create(Device* device, Entry* parent,
                                     const std::filesystem::path& full_path,
                                     const std::string_view name,
                                     const xe_file_facts& facts) {
  const ChildPath path(parent, name);
  auto entry = new HostPathEntry(device, parent, path, full_path);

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
  auto file_handle =
      xe::filesystem::FileHandle::OpenExisting(host_path_, host_access);
  if (!file_handle) {
    // TODO(benvanik): pick correct response.
    return X_STATUS_NO_SUCH_FILE;
  }
  *out_file = new HostPathFile(desired_access, this, std::move(file_handle));
  return X_STATUS_SUCCESS;
}

std::unique_ptr<MappedMemory> HostPathEntry::OpenMapped(MappedMemory::Mode mode,
                                                        size_t offset,
                                                        size_t length) {
  return MappedMemory::Open(host_path_, mode, offset, length);
}

std::unique_ptr<Entry> HostPathEntry::CreateEntryInternal(
    const std::string_view name, uint32_t attributes) {
  const auto full_path = host_path() / xe::to_path(name);
  if (attributes & kFileAttributeDirectory) {
    std::error_code ec;
    if (!std::filesystem::create_directories(full_path, ec)) {
      return nullptr;
    }
  } else {
    auto file = xe::filesystem::OpenFile(full_path, "wb");
    if (!file) {
      return nullptr;
    }
    fclose(file);
  }
  xe_file_facts facts;
  if (!xe_file_facts_read(xe::path_to_utf8(full_path).c_str(), &facts)) {
    return nullptr;
  }
  return std::unique_ptr<Entry>(
      HostPathEntry::Create(device_, this, full_path, name, facts));
}

bool HostPathEntry::DeleteEntryInternal(Entry* entry) {
  const auto full_path = host_path() / xe::to_path(entry->name());
  std::error_code ec;  // avoid exception on remove/remove_all failure
  if (entry->attributes() & kFileAttributeDirectory) {
    // One that is empty, or is not there any more.
    std::filesystem::remove(full_path, ec);
    return !ec;
  } else {
    // Skip directories, they we're handled above.
    if (std::filesystem::is_directory(full_path, ec)) {
      return false;
    }

    if (std::filesystem::exists(full_path, ec)) {
      const auto result = std::filesystem::remove(full_path, ec);
      if (ec) {
        XELOGE("{}: Cannot remove file entry. File: {} Error: {}", __func__,
               full_path, ec.message());
        return false;
      }
    }
    return true;
  }
}

bool HostPathEntry::RenameEntryInternal(Entry* parent,
                                        const std::string_view name) {
  if (is_read_only()) {
    return false;
  }
  // A content package shown as its one file is that file's directory.
  const std::filesystem::path from =
      reported_size_fixed_ ? host_path().parent_path() : host_path();
  const std::filesystem::path to =
      static_cast<HostPathEntry*>(parent)->host_path() / xe::to_path(name);
  std::error_code ec;
  std::filesystem::rename(from, to, ec);
  if (ec) {
    XELOGE("Failed to rename '{}' to '{}': {}", xe::path_to_utf8(from),
           xe::path_to_utf8(to), ec.message());
    return false;
  }
  host_path_ =
      (reported_size_fixed_ ? to / host_path().filename() : to).native();
  return true;
}

void HostPathEntry::ParentMoved() {
  std::filesystem::path moved =
      static_cast<HostPathEntry*>(parent_)->host_path();
  const std::filesystem::path from = host_path();
  if (reported_size_fixed_) {
    moved /= from.parent_path().filename();
  }
  host_path_ = (moved / from.filename()).native();
  Entry::ParentMoved();
}

void HostPathEntry::update() {
  xe_file_facts facts;
  if (!xe_file_facts_read(xe::path_to_utf8(host_path()).c_str(), &facts)) {
    return;
  }
  // Creation time never changes, and posix reports st_ctime here, which
  // moves on every write.
  access_timestamp_ = facts.accessed;
  write_timestamp_ = facts.written;
  // A synthesized size, such as a collapsed package container, must stand.
  if (!facts.directory && !reported_size_fixed_ && !overwritten_) {
    size_ = size_t(facts.size);
    allocation_size_ = xe::round_up(size_, device()->bytes_per_sector());
  }
}

bool HostPathEntry::IsGone() const {
  std::error_code ec;
  return !std::filesystem::exists(host_path_, ec) && !ec;
}

bool HostPathEntry::Overwrite() {
  auto global_lock = global_critical_region_.Acquire();
  if (is_read_only() || (attributes_ & kFileAttributeDirectory) ||
      reported_size_fixed_) {
    return false;
  }
  if (open_files()) {
    // Somebody reads or writes it: the bytes go now.
    std::error_code ec;
    std::filesystem::resize_file(host_path_, 0, ec);
    if (ec) {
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
  if (reported_size_fixed_) {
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
  std::error_code ec;
  if (std::filesystem::file_size(host_path_, ec) != size_ && !ec) {
    std::filesystem::resize_file(host_path_, size_, ec);
  }
  if (ec && ec != std::errc::no_such_file_or_directory) {
    XELOGE("{}: Cannot cut {} to its size: {}", __func__,
           xe::path_to_utf8(host_path()), ec.message());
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
  std::error_code ec;
  const bool empty = std::filesystem::is_empty(host_path_, ec);
  return ec ? Entry::IsEmptyFolder() : empty;
}

}  // namespace vfs
}  // namespace xe
