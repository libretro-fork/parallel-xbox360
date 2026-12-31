/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2023 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_DEVICES_DISC_ZARCHIVE_DEVICE_H_
#define XENIA_VFS_DEVICES_DISC_ZARCHIVE_DEVICE_H_

#include <memory>
#include <string>

#include "xenia/base/host_path.h"
#include "xenia/base/mapped_memory.h"
#include "xenia/vfs/device.h"

#include "libretro/core_zarchive.h"

namespace xe {
namespace vfs {

const fourcc_t kZarMagic = make_fourcc((XE_ZAR_MAGIC >> 24 & 0xFF),
                                       (XE_ZAR_MAGIC >> 16 & 0xFF),
                                       (XE_ZAR_MAGIC >> 8 & 0xFF),
                                       (XE_ZAR_MAGIC & 0xFF));

class DiscZarchiveEntry;

class DiscZarchiveDevice : public Device {
 public:
  DiscZarchiveDevice(const std::string_view mount_path,
                     const xe::HostPath& host_path);
  ~DiscZarchiveDevice() override;

  bool Initialize() override;
  void Dump(StringBuffer* string_buffer) override;
  Entry* ResolvePath(const std::string_view path) override;

  const std::string& name() const override { return name_; }
  uint32_t attributes() const override { return 0; }
  uint32_t component_name_max_length() const override { return 255; }

  uint32_t total_allocation_units() const override { return 128 * 1024; }
  uint32_t available_allocation_units() const override { return 0; }
  uint32_t sectors_per_allocation_unit() const override { return 1; }
  uint32_t bytes_per_sector() const override { return 0x200; }

  xe_zar* reader() const { return reader_.get(); }

 private:
  bool ReadAllEntries(const std::string& path, DiscZarchiveEntry* node,
                      DiscZarchiveEntry* parent);

  std::string name_;
  xe::HostPath host_path_;
  std::unique_ptr<Entry> root_entry_;
  std::unique_ptr<xe_zar, decltype(&xe_zar_close)> reader_{nullptr, &xe_zar_close};
};

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_DEVICES_DISC_ZARCHIVE_DEVICE_H_
