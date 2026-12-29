/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/stfs_metadata.h"

#include "xenia/vfs/devices/xcontent_container_device.h"

namespace xe {
namespace vfs {

std::optional<StfsMetadata> ExtractStfsMetadata(
    const std::filesystem::path& path) {
  const auto header = XContentContainerDevice::ReadContainerHeader(path);
  if (!header || !header->content_header.is_magic_valid()) {
    return std::nullopt;
  }
  const auto& metadata = header->content_metadata;
  return StfsMetadata{
      metadata.execution_info.title_id,
      static_cast<uint32_t>(static_cast<XContentType>(metadata.content_type))};
}

}  // namespace vfs
}  // namespace xe
