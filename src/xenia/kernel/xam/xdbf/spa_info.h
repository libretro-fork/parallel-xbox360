/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XDBF_SPA_INFO_H_
#define XENIA_KERNEL_XAM_XDBF_SPA_INFO_H_

#include <memory>
#include <span>
#include <string_view>

#include "libretro/core_spa.h"
#include "xenia/kernel/xam/xdbf/xdbf_io.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
namespace xam {

// https://github.com/oukiar/freestyledash/blob/master/Freestyle/Tools/XEX/SPA.h
// https://github.com/oukiar/freestyledash/blob/master/Freestyle/Tools/XEX/SPA.cpp

enum class TitleType : uint32_t {
  kSystem = 0,
  kFull = 1,
  kDemo = 2,
  kDownload = 3,
  kUnknown = 4,
  kApp = 5
};

enum class TitleFlags {
  kAlwaysIncludeInProfile = 1,
  kNeverIncludeInProfile = 2,
};

#pragma pack(push, 1)
struct TitleHeaderData {
  xe::be<uint32_t> title_id;
  xe::be<TitleType> title_type;
  xe::be<uint16_t> major;
  xe::be<uint16_t> minor;
  xe::be<uint16_t> build;
  xe::be<uint16_t> revision;
  xe::be<uint32_t> flags;
  xe::be<uint32_t> padding_1;
  xe::be<uint32_t> padding_2;
  xe::be<uint32_t> padding_3;
};
static_assert_size(TitleHeaderData, 32);

struct AchievementTableEntry {
  xe::be<uint16_t> id;
  xe::be<uint16_t> label_id;
  xe::be<uint16_t> description_id;
  xe::be<uint16_t> unachieved_id;
  xe::be<uint32_t> image_id;
  xe::be<uint16_t> gamerscore;
  xe::be<uint16_t> unkE;
  xe::be<uint32_t> flags;
  xe::be<uint32_t> unk14;
  xe::be<uint32_t> unk18;
  xe::be<uint32_t> unk1C;
  xe::be<uint32_t> unk20;
};
static_assert_size(AchievementTableEntry, 0x24);
#pragma pack(pop)

// What a title says of itself, read where it lies.
class SpaInfo {
 public:
  // Of a file that has to stay there, or of a copy.
  explicit SpaInfo(std::span<const uint8_t> file, bool copy = false);
  SpaInfo(const SpaInfo&) = delete;
  SpaInfo& operator=(const SpaInfo&) = delete;

  // If the title has no name in the language, its default language.
  XLanguage GetExistingLanguage(XLanguage language_to_check) const;
  XLanguage default_language() const;

  // The game icon image, if found.
  std::span<const uint8_t> title_icon() const { return GetIcon(kXdbfIdTitle); }
  std::span<const uint8_t> GetIcon(uint64_t id) const;

  bool is_system_app() const {
    return title_header_.title_type == TitleType::kSystem;
  }
  bool include_in_profile() const;

  uint32_t title_id() const { return title_header_.title_id; }
  // A title adds achievements with its updates and downloads.
  uint64_t version() const {
    return uint64_t(title_header_.major) << 48 |
           uint64_t(title_header_.minor) << 32 |
           uint64_t(title_header_.build) << 16 | title_header_.revision;
  }

  // UTF-8, in the file.
  std::string_view GetString(XLanguage language, uint16_t string_id) const;
  std::string_view title_name(XLanguage language) const {
    return GetString(language, kXdbfIdTitle);
  }
  std::string_view title_name() const { return title_name(default_language()); }

  std::span<const AchievementTableEntry> achievements() const;
  std::span<const XdbfContextTableEntry> contexts() const;
  std::span<const XdbfPropertyTableEntry> properties() const;
  // Null if there is none.
  const AchievementTableEntry* GetAchievement(uint32_t id) const;
  const XdbfContextTableEntry* GetContext(uint32_t id) const;
  const XdbfPropertyTableEntry* GetProperty(uint32_t id) const;

  uint32_t total_gamerscore() const;

 private:
  std::unique_ptr<uint8_t[]> copy_;
  xe_spa spa_;
  // Zero without one in the file.
  TitleHeaderData title_header_ = {};
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_XDBF_SPA_INFO_H_
