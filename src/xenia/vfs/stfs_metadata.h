/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_STFS_METADATA_H_
#define XENIA_VFS_STFS_METADATA_H_

#include <cstdint>
#include <filesystem>
#include <optional>

namespace xe {
namespace vfs {

struct StfsMetadata {
  uint32_t title_id = 0;
  uint32_t content_type = 0;
};

// What a package says it is. Nothing for what is no package.
std::optional<StfsMetadata> ExtractStfsMetadata(
    const std::filesystem::path& path);

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_STFS_METADATA_H_
