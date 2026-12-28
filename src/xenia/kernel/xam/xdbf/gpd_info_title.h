/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XDBF_GPD_INFO_TITLE_H_
#define XENIA_KERNEL_XAM_XDBF_GPD_INFO_TITLE_H_

#include "xenia/kernel/xam/xdbf/gpd_info.h"

#include <string>
#include <vector>

namespace xe {
namespace kernel {
namespace xam {

struct X_ACHIEVEMENT_DETAILS {
  xe::be<uint32_t> id;
  xe::be<uint32_t> label_ptr;
  xe::be<uint32_t> description_ptr;
  xe::be<uint32_t> unachieved_ptr;
  xe::be<uint32_t> image_id;
  xe::be<uint32_t> gamerscore;
  X_FILETIME unlock_time;
  xe::be<uint32_t> flags;

  static constexpr size_t kStringBufferSize = 464;
};
static_assert_size(X_ACHIEVEMENT_DETAILS, 36);

struct AchievementDetails {
  uint32_t id = 0;
  std::u16string label;
  std::u16string description;
  std::u16string unachieved;
  uint32_t image_id = 0;
  uint32_t gamerscore = 0;
  X_FILETIME unlock_time;  // 0 unless it is unlocked
  uint32_t flags = 0;

  bool IsUnlocked() const {
    return (flags &
            (static_cast<uint32_t>(AchievementFlags::kAchieved) |
             static_cast<uint32_t>(AchievementFlags::kAchievedOnline))) != 0;
  }
};

class GpdInfoTitle : public GpdInfo {
 public:
  // Unless it is there.
  void AddAchievement(const AchievementDetails& details);

  bool HasAchievement(uint32_t id) const {
    return GetEntry(GpdSection::kAchievement, id, 0) != nullptr;
  }
  // To unlock it, or null.
  X_XDBF_GPD_ACHIEVEMENT* GetAchievementEntry(uint32_t id);

  // Calls |visit(const X_XDBF_GPD_ACHIEVEMENT&)| for each.
  template <typename Visit>
  void VisitAchievements(Visit&& visit) const {
    uint32_t cursor = 0;
    while (const xe_gpd_entry* entry = xe_gpd_next(
               &gpd_, static_cast<uint32_t>(GpdSection::kAchievement),
               sizeof(X_XDBF_GPD_ACHIEVEMENT), &cursor)) {
      visit(*reinterpret_cast<const X_XDBF_GPD_ACHIEVEMENT*>(entry->data));
    }
  }
  // All of them, with their texts.
  std::vector<AchievementDetails> GetAchievements() const;
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe
#endif  // XENIA_KERNEL_XAM_XDBF_GPD_INFO_TITLE_H_
