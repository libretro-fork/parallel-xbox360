/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XDBF_GPD_INFO_PROFILE_H_
#define XENIA_KERNEL_XAM_XDBF_GPD_INFO_PROFILE_H_

#include "xenia/kernel/xam/xdbf/gpd_info.h"

#include <string>
#include <string_view>

namespace xe {
namespace kernel {
namespace xam {

class GpdInfoProfile : public GpdInfo {
 public:
  // In place of one that is there.
  void AddTitle(uint32_t title_id, std::u16string_view title_name,
                uint32_t achievement_count, uint32_t total_gamerscore);

  // Calls |visit(const X_XDBF_GPD_TITLE_PLAYED&)| for each.
  template <typename Visit>
  void VisitTitles(Visit&& visit) const {
    uint32_t cursor = 0;
    while (const xe_gpd_entry* entry =
               xe_gpd_next(&gpd_, static_cast<uint32_t>(GpdSection::kTitle),
                           sizeof(X_XDBF_GPD_TITLE_PLAYED), &cursor)) {
      visit(*reinterpret_cast<const X_XDBF_GPD_TITLE_PLAYED*>(entry->data));
    }
  }
  X_XDBF_GPD_TITLE_PLAYED* GetTitleInfo(uint32_t title_id) {
    xe_gpd_entry* entry =
        GetEntry(GpdSection::kTitle, title_id, sizeof(X_XDBF_GPD_TITLE_PLAYED));
    return entry ? reinterpret_cast<X_XDBF_GPD_TITLE_PLAYED*>(entry->data)
                 : nullptr;
  }
  // It follows the record and fills the rest of the entry.
  std::u16string GetTitleName(uint32_t title_id) const {
    return GetText(GetEntry(GpdSection::kTitle, title_id, 0),
                   sizeof(X_XDBF_GPD_TITLE_PLAYED));
  }
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_XDBF_GPD_INFO_PROFILE_H_
