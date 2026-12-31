/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_VIRTUAL_FILE_SYSTEM_H_
#define XENIA_VFS_VIRTUAL_FILE_SYSTEM_H_

#include <memory>
#include <span>
#include <string>
#include <vector>

#include "libretro/core_path_links.h"
#include "xenia/base/host_path.h"
#include "xenia/base/mutex.h"
#include "xenia/vfs/device.h"
#include "xenia/vfs/entry.h"
#include "xenia/vfs/file.h"

namespace xe {
namespace vfs {

class VirtualFileSystem {
 public:
  VirtualFileSystem();
  ~VirtualFileSystem();

  void Clear();

  bool RegisterDevice(std::unique_ptr<Device> device);
  bool UnregisterDevice(const std::string_view path);
  Device* GetDevice(const std::string_view path);

  bool RegisterSymbolicLink(const std::string_view path,
                            const std::string_view target);
  bool UnregisterSymbolicLink(const std::string_view path);
  bool IsSymbolicLinkRegistered(const std::string_view path);
  bool FindSymbolicLink(const std::string_view path, std::string& target);

  Entry* ResolvePath(const std::string_view path);

  Entry* CreatePath(const std::string_view path, uint32_t attributes);

  X_STATUS OpenFile(Entry* root_entry, const std::string_view path,
                    FileDisposition creation_disposition,
                    uint32_t desired_access, bool is_directory,
                    bool is_non_directory, File** out_file,
                    FileAction* out_action);

  // Gives |entry| the name and the directory of |path|, which starts at
  // |root_entry| or, with none, at a device. A name alone stays where it is.
  X_STATUS RenameEntry(Entry* entry, Entry* root_entry,
                       const std::string_view path, bool replace_existing);

  // Makes |data| all there is in the file at |path|. It is written beside it
  // and then takes its name, so the file is the old one or the new one, never
  // a part. False with the old one as it was.
  bool ReplaceFile(const std::string_view path, std::span<const uint8_t> data);

  // Extract one launch-image leaf into the core content directory. Mapped
  // input is borrowed; failures never publish a partial destination.
  static X_STATUS ExtractContentFile(Entry* entry,
                                     const xe::HostPath& base_path);

 private:
  // What OpenFile opens, made or emptied as it is asked for.
  X_STATUS FindOrCreate(Entry* root_entry, const std::string_view path,
                        FileDisposition creation_disposition, bool wants_write,
                        bool is_directory, bool is_non_directory,
                        EntryHold* out_entry, FileAction* out_action);

  xe::global_critical_region global_critical_region_;
  std::vector<std::unique_ptr<Device>> devices_;
  // Unregistered with files still open on them, such as a save package's
  // whose title has closed it with a request pending: no path leads there.
  std::vector<std::unique_ptr<Device>> retired_devices_;
  void FreeRetiredDevices();
  xe_path_link* symlinks_ = nullptr;
};

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_VIRTUAL_FILE_SYSTEM_H_
