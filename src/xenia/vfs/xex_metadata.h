/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_XEX_METADATA_H_
#define XENIA_VFS_XEX_METADATA_H_

#include "libretro/core_xex_metadata.h"

#include <cstdint>
#include <optional>

#include "xenia/base/host_path.h"

namespace xe {
namespace vfs {

// The title an XEX is of. Nothing for what is no XEX.
std::optional<uint32_t> ReadXexTitleId(const xe_xex_source& source);
std::optional<uint32_t> ReadXexTitleId(const xe::HostPath& path);
std::optional<uint32_t> ReadXexTitleId(const uint8_t* data, size_t size);

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_XEX_METADATA_H_
