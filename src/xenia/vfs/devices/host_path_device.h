/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_DEVICES_HOST_PATH_DEVICE_H_
#define XENIA_VFS_DEVICES_HOST_PATH_DEVICE_H_

#include <string>

#include "xenia/base/host_path.h"
#include "xenia/vfs/device.h"

namespace xe {
namespace vfs {

// Xenia keeps a package thumbnail as a file inside the package directory.
// The console holds it in the STFS header, so the guest never sees it.
inline constexpr char kPackageThumbnailFileName[] = "__thumbnail.png";

class HostPathEntry;

class HostPathDevice : public Device {
 public:
  HostPathDevice(const std::string_view mount_path,
                 const xe::HostPath& host_path, bool read_only,
                 bool collapse_content_packages = false);
  ~HostPathDevice() override;

  bool Initialize() override;
  void Dump(StringBuffer* string_buffer) override;
  Entry* ResolvePath(const std::string_view path) override;

  bool is_read_only() const override { return read_only_; }

  bool supports_concurrent_io() const override { return true; }

  const std::string& name() const override { return name_; }
  uint32_t attributes() const override { return 0; }
  uint32_t component_name_max_length() const override { return 255; }

  uint32_t total_allocation_units() const override { return 128 * 1024; }
  uint32_t available_allocation_units() const override { return 128 * 1024; }
  uint32_t sectors_per_allocation_unit() const override { return 1; }
  uint32_t bytes_per_sector() const override { return 0x200; }

 protected:
  friend class HostPathEntry;
  // In UTF-8.
  const std::string& host_path() const { return host_path_; }

 private:
  // The directories being walked, so that one a link leads back to ends it.
  struct Ancestor {
    const Ancestor* above;
    uint64_t id[2];
  };
  // |path| is the entry's on the host, and is as it was when this returns.
  void PopulateEntry(HostPathEntry* parent_entry, std::string& path,
                     const Ancestor* above);

  std::string name_;
  std::string host_path_;
  std::unique_ptr<Entry> root_entry_;
  bool read_only_;
  bool collapse_content_packages_;
};

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_DEVICES_HOST_PATH_DEVICE_H_
