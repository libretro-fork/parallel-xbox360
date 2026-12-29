/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_DEVICES_HOST_PATH_ENTRY_H_
#define XENIA_VFS_DEVICES_HOST_PATH_ENTRY_H_

#include <algorithm>
#include <string>

#include "xenia/base/filesystem.h"
#include "xenia/vfs/entry.h"

namespace xe {
namespace vfs {

class HostPathDevice;

class HostPathEntry : public Entry {
 public:
  HostPathEntry(Device* device, Entry* parent, const std::string_view path,
                const std::filesystem::path& host_path);
  ~HostPathEntry() override;

  static HostPathEntry* Create(Device* device, Entry* parent,
                               const std::filesystem::path& full_path,
                               const std::string_view name,
                               const xe_file_facts& facts);

  std::filesystem::path host_path() const { return host_path_; }

  X_STATUS Open(uint32_t desired_access, File** out_file) override;

  bool can_map() const override { return true; }
  std::unique_ptr<MappedMemory> OpenMapped(MappedMemory::Mode mode,
                                           size_t offset,
                                           size_t length) override;
  void update() override;

  bool IsGone() const override;
  bool Overwrite() override;
  bool IsEmptyFolder() const override;

  // From the files open on it. The size is known here before the host is
  // asked, for a directory's listing.
  void SetSize(size_t size);
  void Written(size_t end);
  void TimesSet(uint64_t create, uint64_t access, uint64_t write);
  // How much of |length| bytes at |offset| there is to read.
  size_t ReadableBytes(size_t offset, size_t length) const {
    if (!overwritten_) {
      return length;
    }
    const size_t size = size_;
    return offset >= size ? 0 : std::min(length, size - offset);
  }

 private:
  friend class HostPathDevice;

  std::unique_ptr<Entry> CreateEntryInternal(const std::string_view name,
                                             uint32_t attributes) override;
  bool DeleteEntryInternal(Entry* entry) override;
  bool RenameEntryInternal(Entry* parent, const std::string_view name) override;
  void ParentMoved() override;
  void Closed() override;

  // Not a path, which has a list of its parts as well.
  std::filesystem::path::string_type host_path_;
  // When set, size_ is a synthesized value (e.g. an STFS container size for a
  // collapsed content package) and update() must not overwrite it with the
  // backing file's real size.
  bool reported_size_fixed_ = false;
  void CutToSize();
  // Emptied, with the bytes there were still in the host's file past size_:
  // FATX gives a file that grows again the clusters it had, uncleared, and
  // titles read them. They go when the last file open on it is closed.
  bool overwritten_ = false;
  bool written_ = false;  // since the last file open on it was closed
};

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_DEVICES_HOST_PATH_ENTRY_H_
