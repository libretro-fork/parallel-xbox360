/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/devices/host_path_device.h"

#include <cstring>

#include "xenia/base/filesystem.h"
#include "libretro/core_host_file.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/kernel/xfile.h"
#include "xenia/vfs/devices/host_path_entry.h"

namespace xe {
namespace vfs {

HostPathDevice::HostPathDevice(const std::string_view mount_path,
                               const std::filesystem::path& host_path,
                               bool read_only, bool collapse_content_packages)
    : Device(mount_path),
      name_("STFS"),
      host_path_(xe::path_to_utf8(host_path)),
      read_only_(read_only),
      collapse_content_packages_(collapse_content_packages) {}

HostPathDevice::~HostPathDevice() = default;

bool HostPathDevice::Initialize() {
  int there = 0;
  if (xe_host_exists(host_path_.c_str()) != 1 &&
      (read_only_ ||
       (!xe_host_make_directory(host_path_.c_str(), &there) && !there))) {
    XELOGE("Host path {} does not exist", host_path_);
    return false;
  }

  auto root_entry = new HostPathEntry(this, nullptr, "");
  root_entry->attributes_ = kFileAttributeDirectory;
  root_entry_ = std::unique_ptr<Entry>(root_entry);
  std::string path = host_path_;
  PopulateEntry(root_entry, path, nullptr);

  return true;
}

void HostPathDevice::Dump(StringBuffer* string_buffer) {
  auto global_lock = global_critical_region_.Acquire();
  root_entry_->Dump(string_buffer, 0);
}

Entry* HostPathDevice::ResolvePath(const std::string_view path) {
  // The filesystem will have stripped our prefix off already, so the path will
  // be in the form:
  // some\PATH.foo
  XELOGFS("HostPathDevice::ResolvePath({})", path);
  return root_entry_->ResolvePath(path);
}

namespace {

// Content-type folders are named with an 8-digit hex value (e.g. 00000001).
bool IsContentTypeName(const std::string_view name) {
  if (name.size() != 8) {
    return false;
  }
  for (char c : name) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') ||
                     (c >= 'a' && c <= 'f');
    if (!hex) {
      return false;
    }
  }
  return true;
}

// A single-file content package is a directory holding one payload file. The
// thumbnail is Xenia bookkeeping, not game data, so it is ignored. Returns that
// payload's info so the package can be presented as the file itself.
const xe_dir_item* FindSinglePackagePayload(
    const xe::filesystem::DirectoryList& package) {
  const xe_dir_item* payload = nullptr;
  for (const xe_dir_item& item : package) {
    if (item.facts.directory) {
      return nullptr;
    }
    if (std::strcmp(item.name, kPackageThumbnailFileName) == 0) {
      continue;
    }
    if (payload) {
      return nullptr;
    }
    payload = &item;
  }
  return payload;
}

// Size the 360 STFS container would have for a single-file saved-game package.
// Games that stat the raw content path validate this container size, not the
// raw payload. Mirrors the block layout in stfs_container_device.cc.
uint64_t StfsSingleFileContainerSize(uint64_t payload_size) {
  constexpr uint64_t kBlockSize = 0x1000;
  constexpr uint32_t kBlocksPerHash = 2;    // read-write (CON) packages
  constexpr uint64_t kHeaderSize = 0xA000;  // round_up(0x971A metadata, block)
  constexpr uint32_t kLevel[3] = {0xAA, 0xAA * 0xAA, 0xAA * 0xAA * 0xAA};
  const uint32_t data_blocks =
      uint32_t((payload_size + kBlockSize - 1) / kBlockSize);
  // One file-table block, the data blocks, and one spare, matching containers.
  const uint32_t content_blocks = 1 + data_blocks + 1;
  uint64_t block = content_blocks;
  for (int i = 0; i < 3; i++) {
    block += ((content_blocks + kLevel[i]) / kLevel[i]) * kBlocksPerHash;
    if (content_blocks < kLevel[i]) {
      break;
    }
  }
  return kHeaderSize + block * kBlockSize;
}

}  // namespace

void HostPathDevice::PopulateEntry(HostPathEntry* parent_entry,
                                   std::string& path, const Ancestor* above) {
  Ancestor self = {above, {}};
  if (xe_host_identity(path.c_str(), self.id)) {
    for (const Ancestor* seen = above; seen; seen = seen->above) {
      if (seen->id[0] == self.id[0] && seen->id[1] == self.id[1]) {
        XELOGW(
            "HostPathDevice: {} is already on the path being walked; not "
            "following it again",
            path);
        return;
      }
    }
    above = &self;
  }

  const bool is_content_type =
      collapse_content_packages_ && IsContentTypeName(parent_entry->name());
  for (const xe_dir_item& item : xe::filesystem::DirectoryList(path.c_str())) {
    const std::string_view name(item.name, item.length);
    // Xenia bookkeeping, never part of the package the console hands out.
    if (!item.facts.directory && name == kPackageThumbnailFileName) {
      continue;
    }
    // This one's for as long as it is looked at.
    struct Below {
      Below(std::string& path, const std::string_view name)
          : path_(path), size_(path.size()) {
        HostPathEntry::AppendToHostPath(path, name);
      }
      ~Below() { path_.resize(size_); }
      std::string& path_;
      const size_t size_;
    } below(path, name);

    // On the content partition, present a single-file package (a directory
    // under a content-type folder holding one payload file) as that file, the
    // way the console stores it. A game that stats the raw content path then
    // sees the save instead of an empty directory.
    if (is_content_type && item.facts.directory) {
      const xe::filesystem::DirectoryList package(path.c_str());
      if (const xe_dir_item* payload = FindSinglePackagePayload(package)) {
        const uint64_t container_size =
            StfsSingleFileContainerSize(payload->facts.size);
        auto file_entry =
            HostPathEntry::Create(this, parent_entry, name, payload->facts);
        file_entry->payload_ = payload->name;
        // Report the STFS container size, not the raw payload size, and keep it
        // pinned so update() does not reset it to the backing file's size.
        file_entry->size_ = container_size;
        file_entry->allocation_size_ =
            xe::round_up(container_size, bytes_per_sector());
        parent_entry->AddChild(std::unique_ptr<Entry>(file_entry));
        continue;
      }
    }

    auto child = HostPathEntry::Create(this, parent_entry, name, item.facts);
    parent_entry->AddChild(std::unique_ptr<Entry>(child));
    if (item.facts.directory) {
      PopulateEntry(child, path, above);
    }
  }
}

}  // namespace vfs
}  // namespace xe
