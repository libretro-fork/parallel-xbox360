/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/xdbf/gpd_info_title.h"

#include <cstring>

#include "xenia/base/string_util.h"

namespace xe {
namespace kernel {
namespace xam {

X_XDBF_GPD_ACHIEVEMENT* GpdInfoTitle::GetAchievementEntry(uint32_t id) {
  xe_gpd_entry* entry =
      GetEntry(GpdSection::kAchievement, id, sizeof(X_XDBF_GPD_ACHIEVEMENT));
  return entry ? reinterpret_cast<X_XDBF_GPD_ACHIEVEMENT*>(entry->data)
               : nullptr;
}

std::vector<AchievementDetails> GpdInfoTitle::GetAchievements() const {
  std::vector<AchievementDetails> achievements;
  uint32_t cursor = 0;
  while (const xe_gpd_entry* entry =
             xe_gpd_next(&gpd_, static_cast<uint32_t>(GpdSection::kAchievement),
                         sizeof(X_XDBF_GPD_ACHIEVEMENT), &cursor)) {
    const auto& record =
        *reinterpret_cast<const X_XDBF_GPD_ACHIEVEMENT*>(entry->data);
    AchievementDetails& details = achievements.emplace_back();
    details.id = record.id;
    details.image_id = record.image_id;
    details.gamerscore = record.gamerscore;
    details.flags = record.flags;
    if (details.IsUnlocked()) {
      const X_FILETIME unlock_time(static_cast<uint64_t>(record.unlock_time));
      if (unlock_time.is_valid()) {
        details.unlock_time = unlock_time;
      }
    }
    // The texts are one after another behind it, each with its terminator.
    size_t at = sizeof(X_XDBF_GPD_ACHIEVEMENT);
    for (std::u16string* text :
         {&details.label, &details.description, &details.unachieved}) {
      *text = GetText(entry, at);
      at += string_util::size_in_bytes(*text);
    }
  }
  return achievements;
}

void GpdInfoTitle::AddAchievement(const AchievementDetails& details) {
  if (HasAchievement(details.id)) {
    return;
  }

  X_XDBF_GPD_ACHIEVEMENT record;
  record.magic = sizeof(X_XDBF_GPD_ACHIEVEMENT);
  record.id = details.id;
  record.image_id = details.image_id;
  record.gamerscore = details.gamerscore;
  record.flags = details.flags;
  record.unlock_time = 0;

  uint8_t* out = xe_gpd_put(
      &gpd_, static_cast<uint32_t>(GpdSection::kAchievement), details.id,
      static_cast<uint32_t>(sizeof(record) +
                            string_util::size_in_bytes(details.label) +
                            string_util::size_in_bytes(details.description) +
                            string_util::size_in_bytes(details.unachieved)));
  if (!out) {
    return;
  }
  std::memcpy(out, &record, sizeof(record));
  out = PutText(out + sizeof(record), details.label);
  out = PutText(out, details.description);
  PutText(out, details.unachieved);
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
