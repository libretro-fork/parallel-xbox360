/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_GDFX_UTIL_H_
#define XENIA_VFS_GDFX_UTIL_H_

#include <cstdint>
#include <optional>

#include "libretro/core_gdfx.h"

// The disc file system is read in C89 (core_gdfx.h); these give its answers
// the types the callers hold.

namespace xe {
namespace vfs {

constexpr size_t kGdfxSectorSize = XE_GDFX_SECTOR;
constexpr uint16_t kGdfxPaddingOffset = XE_GDFX_PADDING;

inline uint32_t GdfxPaddedEntryOrdinal(uint32_t ordinal) {
  return xe_gdfx_padded_ordinal(ordinal);
}

using GdfxPartitionInfo = xe_gdfx_partition;

inline std::optional<GdfxPartitionInfo> GdfxFindPartition(const uint8_t* data,
                                                          size_t size) {
  GdfxPartitionInfo partition;
  if (!xe_gdfx_find_partition(data, size, &partition)) {
    return std::nullopt;
  }
  return partition;
}

struct GdfxFileLocation {
  size_t offset;
  size_t length;
};

// A file of the root directory, by name without regard to ASCII case. Where
// it says it is may be past the end of the image.
inline std::optional<GdfxFileLocation> GdfxFindFile(
    const uint8_t* data, size_t size, const GdfxPartitionInfo& partition,
    const char* filename) {
  xe_gdfx_entry entry;
  if (!xe_gdfx_find_root_file(data, size, &partition, filename, &entry)) {
    return std::nullopt;
  }
  return GdfxFileLocation{
      partition.game_offset + size_t(entry.sector) * kGdfxSectorSize,
      entry.length};
}

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_GDFX_UTIL_H_
