/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/user_profile.h"

#include <utility>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/mutex.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"

namespace xe {
namespace kernel {
namespace xam {

// The tiles of the profile, and the ones it was given by a camera, which come
// first where there are any.
static constexpr const char* kIconFiles[] = {"tile_64.png", "tile_32.png",
                                             "pp_64.png", "pp_32.png"};

UserProfile::UserProfile(const uint64_t xuid,
                         const X_XAMACCOUNTINFO* account_info)
    : xuid_(xuid), account_info_(*account_info) {
  // 58410A1F checks the user XUID against a mask of 0x00C0000000000000 (3<<54),
  // if non-zero, it prevents the user from playing the game.
  // "You do not have permissions to perform this operation."
  FileData dashboard = ReadFile(fmt::format("{:08X}.gpd", kDashboardID));
  if (dashboard.bytes) {
    dashboard_gpd_.Load(dashboard.bytes.release(), dashboard.size);
  }
  for (size_t i = 0; i < icons_.size(); ++i) {
    icons_[i] = ReadFile(kIconFiles[i]);
  }
}

UserProfile::~UserProfile() {
  uint32_t cursor = 0;
  while (const xe_address_pair* pair =
             xe_address_map_next(&title_gpds_, &cursor)) {
    if (pair->item != &no_gpd_) {
      delete static_cast<GpdInfoTitle*>(pair->item);
    }
  }
  xe_address_map_free(&title_gpds_);
}

std::span<const uint8_t> UserProfile::GetProfileIcon(
    XTileType icon_type) const {
  size_t index;
  switch (icon_type) {
    case XTileType::kGamerTile:
    case XTileType::kLocalGamerTile:
      index = 0;
      break;
    case XTileType::kGamerTileSmall:
    case XTileType::kLocalGamerTileSmall:
      index = 1;
      break;
    case XTileType::kPersonalGamerTile:
      index = icons_[2].bytes ? 2 : 0;
      break;
    case XTileType::kPersonalGamerTileSmall:
      index = icons_[3].bytes ? 3 : 1;
      break;
    default:
      return {};
  }
  return {icons_[index].bytes.get(), icons_[index].size};
}

UserProfile::FileData UserProfile::ReadFile(std::string_view name) const {
  FileData data;
  vfs::File* file = nullptr;
  vfs::FileAction action;
  if (kernel_state()->file_system()->OpenFile(
          nullptr, fmt::format("User_{:016X}:\\{}", xuid_, name),
          vfs::FileDisposition::kOpen, vfs::FileAccess::kGenericRead, false,
          true, &file, &action) != X_STATUS_SUCCESS) {
    return data;
  }
  // Far more than any has.
  constexpr size_t kLargest = 64 * 1024 * 1024;
  const size_t size = file->entry()->size();
  if (size && size <= kLargest) {
    data.bytes.reset(static_cast<uint8_t*>(std::malloc(size)));
  }
  if (data.bytes && (file->ReadSync({data.bytes.get(), size}, 0, &data.size) !=
                         X_STATUS_SUCCESS ||
                     data.size != size)) {
    XELOGW("Cannot read {} of profile {:016X}", name, xuid_);
    data = {};
  }
  file->Destroy();
  return data;
}

GpdInfoTitle* UserProfile::GetTitleGpd(uint32_t title_id) {
  // Any thread of the title may be the first to ask.
  auto lock = xe::global_critical_region::AcquireDirect();
  void* known = xe_address_map_find(&title_gpds_, title_id);
  if (!known) {
    std::unique_ptr<GpdInfoTitle> gpd;
    // A file that is no GPD is left out, and a new one is made on launch.
    if (FileData file = ReadFile(fmt::format("{:08X}.gpd", title_id));
        file.bytes) {
      gpd = std::make_unique<GpdInfoTitle>();
      if (!gpd->Load(file.bytes.release(), file.size)) {
        gpd.reset();
      }
    }
    known = gpd ? gpd.get() : &no_gpd_;
    if (!xe_address_map_set(&title_gpds_, title_id, known)) {
      return nullptr;
    }
    gpd.release();
  }
  return known == &no_gpd_ ? nullptr : static_cast<GpdInfoTitle*>(known);
}

GpdInfoTitle* UserProfile::MakeTitleGpd(uint32_t title_id) {
  auto lock = xe::global_critical_region::AcquireDirect();
  if (GpdInfoTitle* gpd = GetTitleGpd(title_id)) {
    return gpd;
  }
  auto gpd = std::make_unique<GpdInfoTitle>();
  return xe_address_map_set(&title_gpds_, title_id, gpd.get()) ? gpd.release()
                                                               : nullptr;
}

GpdInfo* UserProfile::GetGpd(uint32_t title_id) {
  if (title_id == kDashboardID) {
    return &dashboard_gpd_;
  }
  return GetTitleGpd(title_id);
}

void UserProfile::WriteGpds() {
  auto lock = xe::global_critical_region::AcquireDirect();
  WriteGpd(kDashboardID, dashboard_gpd_);
  uint32_t cursor = 0;
  while (const xe_address_pair* pair =
             xe_address_map_next(&title_gpds_, &cursor)) {
    WriteGpd(pair->address, *static_cast<GpdInfoTitle*>(pair->item));
  }
}

void UserProfile::WriteGpd(uint32_t title_id, GpdInfo& gpd) {
  if (!gpd.changed()) {
    return;
  }
  size_t size;
  // Nothing to write must not empty the file that is there.
  uint8_t* file = gpd.Save(&size);
  if (file && kernel_state()->file_system()->ReplaceFile(
                  fmt::format("User_{:016X}:\\{:08X}.gpd", xuid_, title_id),
                  {file, size})) {
    gpd.Saved();
  }
  std::free(file);
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
