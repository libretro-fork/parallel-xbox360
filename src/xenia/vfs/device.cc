/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/device.h"

#include "libretro/core_clock.h"

namespace xe {
namespace vfs {

uint64_t DriveTiming::Reserve(const Entry* entry, uint64_t offset,
                              size_t length) {
  return enabled_ ? xe_drive_time_reserve(&time_, entry, offset, length,
                                          xe_clock_ms())
                  : 0;
}

Device::Device(const std::string_view mount_path) : mount_path_(mount_path) {}
Device::~Device() = default;

}  // namespace vfs
}  // namespace xe
