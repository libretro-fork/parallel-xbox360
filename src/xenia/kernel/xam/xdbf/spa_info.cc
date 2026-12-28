/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/xdbf/spa_info.h"

#include <algorithm>
#include <cstring>

namespace xe {
namespace kernel {
namespace xam {

SpaInfo::SpaInfo(std::span<const uint8_t> file, bool copy) {
  if (copy && !file.empty()) {
    copy_ = std::make_unique_for_overwrite<uint8_t[]>(file.size());
    std::memcpy(copy_.get(), file.data(), file.size());
    file = {copy_.get(), file.size()};
  }
  xe_spa_open(&spa_, file.data(), file.size());

  xe_xdbf_cursor cursor;
  if (xe_spa_section(&spa_, XE_SPA_METADATA, kXdbfIdXthd, kXdbfSignatureXthd,
                     &cursor)) {
    if (const uint8_t* header =
            xe_xdbf_take(&cursor, sizeof(TitleHeaderData))) {
      std::memcpy(&title_header_, header, sizeof(TitleHeaderData));
    }
  }
}

XLanguage SpaInfo::GetExistingLanguage(XLanguage language_to_check) const {
  return title_name(language_to_check).empty() ? default_language()
                                               : language_to_check;
}

XLanguage SpaInfo::default_language() const {
  xe_xdbf_cursor cursor;
  uint32_t language;
  if (!xe_spa_section(&spa_, XE_SPA_METADATA, kXdbfIdXstc, kXdbfSignatureXstc,
                      &cursor) ||
      !xe_xdbf_take_u32(&cursor, &language)) {
    return XLanguage::kEnglish;
  }
  return static_cast<XLanguage>(language);
}

std::span<const uint8_t> SpaInfo::GetIcon(uint64_t id) const {
  uint32_t size = 0;
  const uint8_t* icon = xe_spa_entry(&spa_, XE_SPA_IMAGE, id, &size);
  return {icon, size};
}

bool SpaInfo::include_in_profile() const {
  const uint32_t flags = title_header_.flags;
  if (flags & static_cast<uint32_t>(TitleFlags::kAlwaysIncludeInProfile)) {
    return true;
  }
  if (flags & static_cast<uint32_t>(TitleFlags::kNeverIncludeInProfile)) {
    return false;
  }
  return title_header_.title_type != TitleType::kDemo;
}

std::string_view SpaInfo::GetString(XLanguage language,
                                    uint16_t string_id) const {
  if (language == XLanguage::kInvalid || language >= XLanguage::kMaxLanguages) {
    return {};
  }
  uint32_t length = 0;
  const char* text =
      xe_spa_string(&spa_, static_cast<uint32_t>(language), string_id, &length);
  return {text, length};
}

std::span<const AchievementTableEntry> SpaInfo::achievements() const {
  uint32_t count;
  const uint8_t* records =
      xe_spa_table(&spa_, kXdbfIdXach, kXdbfSignatureXach, false,
                   sizeof(AchievementTableEntry), &count);
  return {reinterpret_cast<const AchievementTableEntry*>(records), count};
}

std::span<const XdbfContextTableEntry> SpaInfo::contexts() const {
  uint32_t count;
  const uint8_t* records =
      xe_spa_table(&spa_, kXdbfIdXctx, kXdbfSignatureXcxt, true,
                   sizeof(XdbfContextTableEntry), &count);
  return {reinterpret_cast<const XdbfContextTableEntry*>(records), count};
}

std::span<const XdbfPropertyTableEntry> SpaInfo::properties() const {
  uint32_t count;
  const uint8_t* records =
      xe_spa_table(&spa_, kXdbfIdXprp, kXdbfSignatureXprp, false,
                   sizeof(XdbfPropertyTableEntry), &count);
  return {reinterpret_cast<const XdbfPropertyTableEntry*>(records), count};
}

template <typename T>
static const T* FindById(std::span<const T> records, uint32_t id) {
  const auto it = std::ranges::find_if(
      records, [id](const T& record) { return record.id == id; });
  return it == records.end() ? nullptr : &*it;
}

const AchievementTableEntry* SpaInfo::GetAchievement(uint32_t id) const {
  return FindById(achievements(), id);
}

const XdbfContextTableEntry* SpaInfo::GetContext(uint32_t id) const {
  return FindById(contexts(), id);
}

const XdbfPropertyTableEntry* SpaInfo::GetProperty(uint32_t id) const {
  return FindById(properties(), id);
}

uint32_t SpaInfo::total_gamerscore() const {
  uint32_t sum = 0;
  for (const AchievementTableEntry& entry : achievements()) {
    sum += entry.gamerscore;
  }
  return sum;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
