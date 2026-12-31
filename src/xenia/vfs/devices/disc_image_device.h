/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_DEVICES_DISC_IMAGE_DEVICE_H_
#define XENIA_VFS_DEVICES_DISC_IMAGE_DEVICE_H_

#include <memory>
#include <string>

#include "xenia/base/host_path.h"
#include "xenia/base/mapped_memory.h"
#include "xenia/vfs/device.h"

#include "libretro/core_gdfx.h"

namespace xe {
namespace vfs {

class DiscImageEntry;

constexpr fourcc_t kXSFSignature = make_fourcc(0x58, 0x53, 0x46, 0x1A);

class DiscImageDevice : public Device {
 public:
  DiscImageDevice(const std::string_view mount_path,
                  const xe::HostPath& host_path);
  ~DiscImageDevice() override;

  // Whether the file has a disc's volume descriptor. Its directories are not
  // looked at.
  static bool IsDiscImage(const xe::HostPath& host_path);

  bool Initialize() override;
  void Dump(StringBuffer* string_buffer) override;
  Entry* ResolvePath(const std::string_view path) override;

  bool supports_concurrent_io() const override { return true; }

  const std::string& name() const override { return name_; }
  uint32_t attributes() const override { return 0; }
  uint32_t component_name_max_length() const override { return 255; }

  uint32_t total_allocation_units() const override {
    return uint32_t(mmap_->size() / sectors_per_allocation_unit() /
                    bytes_per_sector());
  }
  uint32_t available_allocation_units() const override { return 0; }
  uint32_t sectors_per_allocation_unit() const override { return 1; }
  uint32_t bytes_per_sector() const override { return 0x200; }

 private:
  std::string name_;
  xe::HostPath host_path_;
  std::unique_ptr<Entry> root_entry_;
  std::unique_ptr<MappedMemory> mmap_;

  // Reads one directory's table into |parent|, then the tables of the
  // directories in it. |stack| is the walk's scratch, shared by all of them.
  bool ReadDirectory(const xe_gdfx_partition& partition, uint32_t sector,
                     uint32_t length, DiscImageEntry* parent, uint32_t* stack,
                     uint32_t depth);
};

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_DEVICES_DISC_IMAGE_DEVICE_H_
