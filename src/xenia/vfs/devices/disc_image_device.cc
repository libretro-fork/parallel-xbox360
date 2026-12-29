/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/devices/disc_image_device.h"

#include <memory>
#include <new>

#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/vfs/devices/disc_image_entry.h"

#include "libretro/core_svod.h"

namespace xe {
namespace vfs {

namespace {
// Deeper than any path a title can name: directories that contain each other
// end here.
constexpr uint32_t kMaxDirectoryDepth = 128;
// January 1, 1970 (UTC) in 100-nanosecond intervals.
constexpr uint64_t kEpochTimestamp = 10000 * 11644473600000ull;
}  // namespace

DiscImageDevice::DiscImageDevice(const std::string_view mount_path,
                                 const std::filesystem::path& host_path)
    : Device(mount_path), name_("GDFX"), host_path_(host_path) {}

DiscImageDevice::~DiscImageDevice() = default;

bool DiscImageDevice::IsDiscImage(const std::filesystem::path& host_path) {
  xe_gdfx_partition partition;
  const auto image = MappedMemory::Open(host_path, MappedMemory::Mode::kRead);
  return image &&
         xe_gdfx_find_partition(image->data(), image->size(), &partition);
}

bool DiscImageDevice::Initialize() {
  mmap_ = MappedMemory::Open(host_path_, MappedMemory::Mode::kRead);
  if (!mmap_) {
    XELOGE("Disc image could not be mapped");
    return false;
  } else {
    XELOGFS("DiscImageDevice::Initialize");
  }

  xe_gdfx_partition partition;
  if (!xe_gdfx_find_partition(mmap_->data(), mmap_->size(), &partition)) {
    XELOGE("Failed to verify disc image header: no game partition found");
    return false;
  }

  // One block for every directory's walk, here at mount.
  std::unique_ptr<uint32_t[]> stack(
      new (std::nothrow) uint32_t[XE_GDFX_WALK_STACK_MAX]);
  if (!stack) {
    XELOGE("Failed to read all GDFX entries: out of memory");
    return false;
  }

  auto root_entry = new DiscImageEntry(this, nullptr, "", mmap_.get());
  root_entry->attributes_ = kFileAttributeDirectory;
  root_entry_ = std::unique_ptr<Entry>(root_entry);
  if (!ReadDirectory(partition, partition.root_sector, partition.root_size,
                     root_entry, stack.get(), 0)) {
    XELOGE("Failed to read all GDFX entries: the directory is damaged");
    return false;
  }
  return true;
}

void DiscImageDevice::Dump(StringBuffer* string_buffer) {
  auto global_lock = global_critical_region_.Acquire();
  root_entry_->Dump(string_buffer, 0);
}

Entry* DiscImageDevice::ResolvePath(const std::string_view path) {
  // The filesystem will have stripped our prefix off already, so the path will
  // be in the form:
  // some\PATH.foo
  XELOGFS("DiscImageDevice::ResolvePath({})", path);
  return root_entry_->ResolvePath(path);
}

bool DiscImageDevice::ReadDirectory(const xe_gdfx_partition& partition,
                                    uint32_t sector, uint32_t length,
                                    DiscImageEntry* parent, uint32_t* stack,
                                    uint32_t depth) {
  if (depth > kMaxDirectoryDepth) {
    return false;
  }
  const uint8_t* table =
      xe_gdfx_data(mmap_->data(), mmap_->size(), &partition, sector, length);
  if (!table) {
    // Not all inside the image.
    return false;
  }

  xe_gdfx_walk walk;
  xe_gdfx_entry found;
  xe_gdfx_walk_init(&walk, table, length, stack, XE_GDFX_WALK_STACK_MAX);
  while (xe_gdfx_walk_next(&walk, &found)) {
    // The name is stored as Windows-1252: to UTF-8, here on the stack. No
    // character of it takes more than three bytes.
    char name[255 * 3];
    const uint8_t* stored = reinterpret_cast<const uint8_t*>(found.name);
    const size_t name_size = xe_svod_name_size(stored, found.name_length);
    if (name_size > sizeof(name) ||
        !xe_svod_name_write(name, sizeof(name), stored, found.name_length)) {
      return false;
    }

    auto entry = DiscImageEntry::Create(
        this, parent, std::string_view(name, name_size), mmap_.get());
    entry->attributes_ = found.attributes | kFileAttributeReadOnly;
    entry->size_ = found.length;
    entry->allocation_size_ = xe::round_up(found.length, bytes_per_sector());
    entry->create_timestamp_ = kEpochTimestamp;
    entry->access_timestamp_ = kEpochTimestamp;
    entry->write_timestamp_ = kEpochTimestamp;
    // A directory's sector is kept here until its table is read below; a
    // file's is where its data is.
    entry->data_offset_ =
        (found.attributes & kFileAttributeDirectory)
            ? found.sector
            : partition.game_offset + size_t(found.sector) * XE_GDFX_SECTOR;
    entry->data_size_ =
        (found.attributes & kFileAttributeDirectory) ? 0 : found.length;
    parent->AddChild(std::move(entry));
  }
  if (walk.damaged) {
    return false;
  }

  // The walk is over, so the directories in it can use its scratch.
  for (auto& child : parent->children()) {
    if (!(child->attributes() & kFileAttributeDirectory)) {
      continue;
    }
    auto directory = static_cast<DiscImageEntry*>(child.get());
    const uint32_t child_sector = uint32_t(directory->data_offset_);
    directory->data_offset_ = 0;
    // Nothing to read for a leaf.
    if (directory->size_ &&
        !ReadDirectory(partition, child_sector, uint32_t(directory->size_),
                       directory, stack, depth + 1)) {
      return false;
    }
  }
  return true;
}

}  // namespace vfs
}  // namespace xe
