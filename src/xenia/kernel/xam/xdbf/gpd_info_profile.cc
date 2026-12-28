/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/xdbf/gpd_info_profile.h"

#include <cstring>

#include "xenia/base/string_util.h"

namespace xe {
namespace kernel {
namespace xam {

void GpdInfoProfile::AddTitle(uint32_t title_id, std::u16string_view title_name,
                              uint32_t achievement_count,
                              uint32_t total_gamerscore) {
  X_XDBF_GPD_TITLE_PLAYED record = {};
  record.title_id = title_id;
  record.achievements_count = achievement_count;
  record.gamerscore_total = total_gamerscore;

  uint8_t* out =
      xe_gpd_put(&gpd_, static_cast<uint32_t>(GpdSection::kTitle), title_id,
                 static_cast<uint32_t>(sizeof(record) +
                                       string_util::size_in_bytes(title_name)));
  if (out) {
    std::memcpy(out, &record, sizeof(record));
    PutText(out + sizeof(record), title_name);
  }
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
