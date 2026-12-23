/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/xdbf/spa_info.h"

#include <tuple>

#include <cstring>

#include "libretro/core_xdbf.h"

namespace xe {
namespace kernel {
namespace xam {

SpaInfo::SpaInfo(const std::span<uint8_t> buffer) : XdbfFile(buffer) {
  // On creation we only need to load basic info. This is to prevent unnecessary
  // load if we have updated SPA in TU/DLC.
  LoadTitleInformation();
}

void SpaInfo::Load() {
  LoadLanguageData();
  LoadAchievements();
  LoadProperties();
  LoadContexts();
  LoadPresenceModes();
  LoadMatchmaking();
  LoadStatsViews();
}

bool operator<(const SpaInfo& first, const SpaInfo& second) {
  return std::tie(first.title_header_.major, first.title_header_.minor,
                  first.title_header_.build, first.title_header_.revision) <
         std::tie(second.title_header_.major, second.title_header_.minor,
                  second.title_header_.build, second.title_header_.revision);
}

bool operator==(const SpaInfo& first, const SpaInfo& second) {
  return std::tie(first.title_header_.major, first.title_header_.minor,
                  first.title_header_.build, first.title_header_.revision) ==
         std::tie(second.title_header_.major, second.title_header_.minor,
                  second.title_header_.build, second.title_header_.revision);
}

bool operator<=(const SpaInfo& first, const SpaInfo& second) {
  return first < second || first == second;
}

// The file is the title's. Each section is read through a cursor that stops at
// the end of its entry, and a count is taken only as far as its records are
// there.
static bool OpenSection(const Entry* entry, uint32_t magic,
                        xe_xdbf_cursor* cursor) {
  if (!entry) {
    return false;
  }
  xe_xdbf_cursor_set(cursor, entry->data.data(), entry->data.size());
  return xe_xdbf_take_section(cursor, magic, nullptr) != 0;
}

// An XPBM section: a count of contexts, one of properties, then the ids.
static bool ReadPropertyBag(xe_xdbf_cursor* cursor, PropertyBag* bag) {
  const size_t start = cursor->at;
  uint32_t size, contexts_count, properties_count;
  if (!xe_xdbf_take_section(cursor, kXdbfSignatureXpbm, &size) ||
      !xe_xdbf_take_u32(cursor, &contexts_count) ||
      !xe_xdbf_take_u32(cursor, &properties_count)) {
    return false;
  }
  const uint8_t* contexts =
      xe_xdbf_take_array(cursor, contexts_count, sizeof(uint32_t));
  const uint8_t* properties =
      xe_xdbf_take_array(cursor, properties_count, sizeof(uint32_t));
  if (!contexts || !properties) {
    return false;
  }
  for (uint32_t i = 0; i < contexts_count; i++) {
    xe::be<uint32_t> id;
    memcpy(&id, contexts + size_t(i) * sizeof(uint32_t), sizeof(id));
    bag->contexts.insert(id);
  }
  for (uint32_t i = 0; i < properties_count; i++) {
    xe::be<uint32_t> id;
    memcpy(&id, properties + size_t(i) * sizeof(uint32_t), sizeof(id));
    bag->properties.insert(id);
  }
  return xe_xdbf_section_end(cursor, start, size) != 0;
}

void SpaInfo::LoadLanguageData() {
  for (uint64_t language = 1;
       language < static_cast<uint64_t>(XLanguage::kMaxLanguages); language++) {
    xe_xdbf_cursor cursor;
    uint32_t count;
    if (!OpenSection(
            GetEntry(static_cast<uint16_t>(SpaSection::kStringTable), language),
            kXdbfSignatureXstr, &cursor) ||
        !xe_xdbf_take_u16(&cursor, &count)) {
      continue;
    }

    XdbfLanguageStrings strings;

    for (uint32_t i = 0; i < count; i++) {
      uint32_t id, length;
      if (!xe_xdbf_take_u16(&cursor, &id) ||
          !xe_xdbf_take_u16(&cursor, &length)) {
        break;
      }
      const uint8_t* text = xe_xdbf_take(&cursor, length);
      if (!text) {
        break;
      }
      strings[static_cast<uint16_t>(id)].assign(
          reinterpret_cast<const char*>(text), length);
    }

    language_strings_[static_cast<XLanguage>(language)] = std::move(strings);
  }
}

void SpaInfo::LoadAchievements() {
  xe_xdbf_cursor cursor;
  uint32_t count;
  if (!OpenSection(
          GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXach),
          kXdbfSignatureXach, &cursor) ||
      !xe_xdbf_take_u16(&cursor, &count)) {
    return;
  }

  count = static_cast<uint32_t>(
      xe_xdbf_fit(&cursor, count, sizeof(AchievementTableEntry)));
  auto ptr = reinterpret_cast<const AchievementTableEntry*>(
      xe_xdbf_take_array(&cursor, count, sizeof(AchievementTableEntry)));

  achievements_.reserve(count);
  for (uint32_t i = 0; ptr && i < count; i++) {
    achievements_.push_back(&ptr[i]);
  }
}

void SpaInfo::LoadProperties() {
  xe_xdbf_cursor cursor;
  uint32_t count;
  if (!OpenSection(
          GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXprp),
          kXdbfSignatureXprp, &cursor) ||
      !xe_xdbf_take_u16(&cursor, &count)) {
    return;
  }

  count = static_cast<uint32_t>(
      xe_xdbf_fit(&cursor, count, sizeof(XdbfPropertyTableEntry)));
  auto ptr = reinterpret_cast<const XdbfPropertyTableEntry*>(
      xe_xdbf_take_array(&cursor, count, sizeof(XdbfPropertyTableEntry)));

  properties_.reserve(count);
  for (uint32_t i = 0; ptr && i < count; i++) {
    properties_.push_back(&ptr[i]);
  }
}

void SpaInfo::LoadContexts() {
  xe_xdbf_cursor cursor;
  uint32_t count;
  if (!OpenSection(
          GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXctx),
          kXdbfSignatureXcxt, &cursor) ||
      !xe_xdbf_take_u32(&cursor, &count)) {
    return;
  }

  count = static_cast<uint32_t>(
      xe_xdbf_fit(&cursor, count, sizeof(XdbfContextTableEntry)));
  auto ptr = reinterpret_cast<const XdbfContextTableEntry*>(
      xe_xdbf_take_array(&cursor, count, sizeof(XdbfContextTableEntry)));

  contexts_.reserve(count);
  for (uint32_t i = 0; ptr && i < count; i++) {
    contexts_.push_back(&ptr[i]);
  }
}

void SpaInfo::LoadStatsViews() {
  xe_xdbf_cursor cursor;
  uint32_t shared_view_count;
  if (!OpenSection(
          GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXvc2),
          kXdbfSignatureXvc2, &cursor) ||
      !xe_xdbf_take_u16(&cursor, &shared_view_count)) {
    return;
  }

  std::vector<SharedView> shared_views = {};

  for (uint32_t i = 0; i < shared_view_count; i++) {
    SharedViewMetaTableEntry meta;
    const uint8_t* meta_ptr = xe_xdbf_take(&cursor, sizeof(meta));
    if (!meta_ptr) {
      return;
    }
    memcpy(&meta, meta_ptr, sizeof(meta));

    const uint32_t column_count = meta.column_count;
    const uint32_t row_count = meta.row_count;
    const uint8_t* columns =
        xe_xdbf_take_array(&cursor, column_count, sizeof(ViewFieldEntry));
    const uint8_t* rows =
        xe_xdbf_take_array(&cursor, row_count, sizeof(ViewFieldEntry));
    if (!columns || !rows) {
      return;
    }

    SharedView shared_view = {};
    shared_view.column_entries.resize(column_count);
    if (column_count) {
      memcpy(shared_view.column_entries.data(), columns,
             size_t(column_count) * sizeof(ViewFieldEntry));
    }
    shared_view.row_entries.resize(row_count);
    if (row_count) {
      memcpy(shared_view.row_entries.data(), rows,
             size_t(row_count) * sizeof(ViewFieldEntry));
    }

    if (!ReadPropertyBag(&cursor, &shared_view.property_bag)) {
      return;
    }

    shared_views.push_back(std::move(shared_view));
  }

  uint32_t tables_count;
  if (!xe_xdbf_take_u16(&cursor, &tables_count)) {
    return;
  }
  tables_count = static_cast<uint32_t>(
      xe_xdbf_fit(&cursor, tables_count, sizeof(StatsViewTableEntry)));
  const uint8_t* views =
      xe_xdbf_take_array(&cursor, tables_count, sizeof(StatsViewTableEntry));

  stats_views_.reserve(tables_count);
  for (uint32_t i = 0; views && i < tables_count; i++) {
    ViewTable view_table = {};
    memcpy(&view_table.view_entry,
           views + size_t(i) * sizeof(StatsViewTableEntry),
           sizeof(StatsViewTableEntry));

    // What are kContextByProperty and kContextByContext views?
    assert_zero(static_cast<uint32_t>(GetViewType(view_table.view_entry.flags)));

    if (view_table.view_entry.shared_index < shared_views.size()) {
      view_table.shared_view = shared_views[view_table.view_entry.shared_index];
    }

    stats_views_.push_back(std::move(view_table));
  }
}

void SpaInfo::LoadPresenceModes() {
  xe_xdbf_cursor cursor;
  uint32_t presence_modes_count;
  if (!OpenSection(
          GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXrpt),
          kXdbfSignatureXrpt, &cursor) ||
      !ReadPropertyBag(&cursor, &presence_.property_bag) ||
      !xe_xdbf_take_u16(&cursor, &presence_modes_count)) {
    return;
  }

  for (uint32_t i = 0; i < presence_modes_count; i++) {
    PropertyBag property_bag = {};
    if (!ReadPropertyBag(&cursor, &property_bag)) {
      return;
    }
    presence_.presence_modes.push_back(std::move(property_bag));
  }
}

void SpaInfo::LoadMatchmaking() {
  xe_xdbf_cursor cursor;
  if (!OpenSection(
          GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXmat),
          kXdbfSignatureXmat, &cursor)) {
    return;
  }
  ReadPropertyBag(&cursor, &matchmaking_);
}

const uint8_t* SpaInfo::ReadXLast(uint32_t& compressed_size,
                                  uint32_t& decompressed_size) {
  xe_xdbf_cursor cursor;
  uint32_t filename_length, compressed, decompressed;
  if (!OpenSection(
          GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXsrc),
          kXdbfSignatureXsrc, &cursor) ||
      !xe_xdbf_take_u32(&cursor, &filename_length) ||
      !xe_xdbf_take(&cursor, filename_length) ||
      !xe_xdbf_take_u32(&cursor, &decompressed) ||
      !xe_xdbf_take_u32(&cursor, &compressed)) {
    return nullptr;
  }

  // No more of the stream than the entry holds.
  compressed = static_cast<uint32_t>(xe_xdbf_fit(&cursor, compressed, 1));
  compressed_size = compressed;
  decompressed_size = decompressed;
  return xe_xdbf_take(&cursor, compressed);
}

XLanguage SpaInfo::GetExistingLanguage(XLanguage language_to_check) const {
  // A bit of a hack. Check if title in specific language exist.
  // If it doesn't then for sure language is not supported.
  return title_name(language_to_check).empty() ? default_language()
                                               : language_to_check;
}

std::span<const uint8_t> SpaInfo::title_icon() const {
  return GetIcon(kXdbfIdTitle);
}

XLanguage SpaInfo::default_language() const {
  auto block =
      GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXstc);
  if (!block || block->data.size() < sizeof(XdbfXstc)) {
    return XLanguage::kEnglish;
  }

  auto xstc = reinterpret_cast<const XdbfXstc*>(block->data.data());
  return static_cast<XLanguage>(static_cast<uint32_t>(xstc->default_language));
}

bool SpaInfo::is_system_app() const {
  return title_header_.title_type == TitleType::kSystem;
}

bool SpaInfo::is_demo() const {
  return title_header_.title_type == TitleType::kDemo;
}

bool SpaInfo::include_in_profile() const {
  if (title_header_.flags &
      static_cast<uint32_t>(TitleFlags::kAlwaysIncludeInProfile)) {
    return true;
  }

  if (title_header_.flags &
      static_cast<uint32_t>(TitleFlags::kNeverIncludeInProfile)) {
    return false;
  }

  return !is_demo();
}

uint32_t SpaInfo::title_id() const { return title_header_.title_id; }

std::string SpaInfo::title_name() const {
  return GetStringTableEntry(default_language(), kXdbfIdTitle);
}

std::string SpaInfo::title_name(XLanguage language) const {
  return GetStringTableEntry(language, kXdbfIdTitle);
}

// PRIVATE
void SpaInfo::LoadTitleInformation() {
  xe_xdbf_cursor cursor;
  if (!OpenSection(
          GetEntry(static_cast<uint16_t>(SpaSection::kMetadata), kXdbfIdXthd),
          kXdbfSignatureXthd, &cursor)) {
    return;
  }

  const uint8_t* ptr = xe_xdbf_take(&cursor, sizeof(TitleHeaderData));
  if (ptr) {
    memcpy(&title_header_, ptr, sizeof(TitleHeaderData));
  }
}

std::string SpaInfo::GetStringTableEntry(XLanguage language,
                                         uint16_t string_id) const {
  auto language_table = language_strings_.find(language);
  if (language_table == language_strings_.cend()) {
    return "";
  }

  auto entry = language_table->second.find(string_id);
  if (entry == language_table->second.cend()) {
    return "";
  }

  return entry->second;
}

const AchievementTableEntry* SpaInfo::GetAchievement(uint32_t id) {
  return GetSpaEntry<const AchievementTableEntry*>(achievements_, id);
}

const XdbfContextTableEntry* SpaInfo::GetContext(uint32_t id) {
  return GetSpaEntry<const XdbfContextTableEntry*>(contexts_, id);
}

const XdbfPropertyTableEntry* SpaInfo::GetProperty(uint32_t id) {
  return GetSpaEntry<const XdbfPropertyTableEntry*>(properties_, id);
}

const std::optional<PropertyBag> SpaInfo::GetPresenceMode(
    uint32_t context_value) const {
  std::optional<PropertyBag> entry = std::nullopt;

  if (context_value < presence_.presence_modes.size()) {
    entry = presence_.presence_modes.at(context_value);
  }

  return entry;
}

const std::optional<ViewTable> SpaInfo::GetStatsView(uint32_t id) {
  const auto itr = std::ranges::find_if(
      stats_views_,
      [id](const ViewTable& view) { return view.view_entry.id == id; });

  return itr != stats_views_.cend() ? std::make_optional(*itr) : std::nullopt;
}

template <typename T>
T SpaInfo::GetSpaEntry(std::vector<T>& container, uint32_t id) {
  for (const auto& entry : container) {
    if (entry->id != id) {
      continue;
    }
    return entry;
  }
  return nullptr;
}

std::span<const uint8_t> SpaInfo::GetIcon(uint64_t id) const {
  auto entry = GetEntry(static_cast<uint16_t>(SpaSection::kImage), id);
  if (!entry) {
    return {};
  }
  return {entry->data.data(), entry->data.size()};
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
