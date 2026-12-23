/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/xdbf/gpd_info.h"
#include "libretro/core_xdbf.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/user_settings.h"

namespace xe {
namespace kernel {
namespace xam {

GpdInfo::GpdInfo() : XdbfFile(), title_id_(-1) {}
GpdInfo::GpdInfo(const uint32_t title_id) : XdbfFile(), title_id_(title_id) {
  header_.entry_count = 1 * base_entry_count;
  header_.free_count = 1 * base_entry_count;
  header_.free_used = 1;

  // Add free entry at the end
  XdbfFileLoc loc;
  loc.size = 0xFFFFFFFF;
  loc.offset = 0;

  free_entries_.push_back(loc);
}

GpdInfo::GpdInfo(const uint32_t title_id, const std::vector<uint8_t> buffer)
    : XdbfFile({buffer.data(), buffer.size()}), title_id_(title_id) {}

std::span<const uint8_t> GpdInfo::GetImage(uint64_t id) const {
  const Entry* entry = GetEntry(static_cast<uint16_t>(GpdSection::kImage), id);

  if (!entry) {
    return {};
  }

  return {entry->data.data(), entry->data.size()};
}

void GpdInfo::AddImage(uint32_t id, std::span<const uint8_t> image_data) {
  Entry* entry = GetEntry(static_cast<uint16_t>(GpdSection::kImage), id);

  if (entry || !image_data.size()) {
    return;
  }

  Entry new_entry(id, static_cast<uint16_t>(GpdSection::kImage),
                  static_cast<uint32_t>(image_data.size()));

  memcpy(new_entry.data.data(), image_data.data(), image_data.size());

  UpsertEntry(&new_entry);
}

Entry* GpdInfo::GetSettingEntry(uint32_t id) {
  Entry* entry = GetEntry(static_cast<uint16_t>(GpdSection::kSetting), id);

  if (!entry || entry->data.size() < sizeof(X_XDBF_GPD_SETTING_HEADER)) {
    return nullptr;
  }

  return entry;
}

X_XDBF_GPD_SETTING_HEADER* GpdInfo::GetSetting(uint32_t id) {
  Entry* entry = GetSettingEntry(id);

  if (!entry) {
    return nullptr;
  }

  return reinterpret_cast<X_XDBF_GPD_SETTING_HEADER*>(entry->data.data());
}

std::span<const uint8_t> GpdInfo::GetSettingData(uint32_t id) {
  const Entry* entry = GetSettingEntry(id);

  if (!entry) {
    return {};
  }

  const auto setting =
      reinterpret_cast<const X_XDBF_GPD_SETTING_HEADER*>(entry->data.data());

  if (setting->setting_type != X_USER_DATA_TYPE::BINARY &&
      setting->setting_type != X_USER_DATA_TYPE::WSTRING) {
    return {};
  }

  // The declared size comes from the file, clamp it to what the entry holds
  const size_t available =
      entry->data.size() - sizeof(X_XDBF_GPD_SETTING_HEADER);
  const size_t size =
      std::min(static_cast<size_t>(setting->base_data.binary.size), available);

  return {entry->data.data() + sizeof(X_XDBF_GPD_SETTING_HEADER), size};
}

void GpdInfo::UpsertSetting(const UserSetting* setting_data) {
  const auto serialized_data = setting_data->Serialize();

  Entry new_entry(setting_data->get_setting_id(),
                  static_cast<uint16_t>(GpdSection::kSetting),
                  static_cast<uint32_t>(serialized_data.size()));

  memcpy(new_entry.data.data(), serialized_data.data(), serialized_data.size());

  UpsertEntry(&new_entry);
}

std::u16string GpdInfo::GetString(uint32_t id) const {
  const Entry* entry = GetEntry(static_cast<uint16_t>(GpdSection::kString), id);
  if (!entry) {
    return {};
  }

  return string_util::read_u16string_and_swap(
      reinterpret_cast<const char16_t*>(entry->data.data()),
      entry->data.size() / sizeof(char16_t));
}

void GpdInfo::AddString(uint32_t id, std::u16string string_data) {
  // Check if the string already exists with the same value
  const Entry* existing_entry =
      GetEntry(static_cast<uint16_t>(GpdSection::kString), id);
  if (existing_entry) {
    std::u16string existing_string = string_util::read_u16string_and_swap(
        reinterpret_cast<const char16_t*>(existing_entry->data.data()),
        existing_entry->data.size() / sizeof(char16_t));
    if (existing_string == string_data) {
      // String hasn't changed, no need to update
      return;
    }
  }

  const uint32_t entry_size =
      static_cast<uint32_t>(string_util::size_in_bytes(string_data));

  Entry new_entry(id, static_cast<uint16_t>(GpdSection::kString), entry_size);

  string_util::copy_and_swap_truncating(
      reinterpret_cast<char16_t*>(new_entry.data.data()), string_data,
      string_data.length() + 1);

  UpsertEntry(&new_entry);
}

std::vector<uint8_t> GpdInfo::Serialize() const {
  // Sized by what is held, not by the header's counts: a table has a row for
  // every entry, and the data reaches the end of the last of them.
  XdbfHeader header = header_;
  const uint32_t entry_count = xe_xdbf_table_count(
      header_.entry_count, static_cast<uint32_t>(entries_.size()),
      base_entry_count);
  const uint32_t free_count = xe_xdbf_table_count(
      header_.free_count, static_cast<uint32_t>(free_entries_.size()),
      base_entry_count);
  uint32_t data_size =
      free_entries_.empty() ? 0 : free_entries_.back().offset.get();
  for (const Entry& entry : entries_) {
    if (!xe_xdbf_extent(&data_size, entry.info.offset,
                        static_cast<uint32_t>(entry.data.size()))) {
      return {};
    }
  }
  uint32_t gpd_size;
  if (entry_count < entries_.size() || free_count < free_entries_.size() ||
      !xe_xdbf_file_bytes(entry_count, free_count, data_size, &gpd_size)) {
    return {};
  }
  header.entry_count = entry_count;
  header.entry_used = static_cast<uint32_t>(entries_.size());
  header.free_count = free_count;
  header.free_used = static_cast<uint32_t>(free_entries_.size());

  // Zeroed, so the unused table rows and the gaps need no fill.
  std::vector<uint8_t> data(gpd_size);

  uint8_t* write_ptr = data.data();
  memcpy(write_ptr, &header, sizeof(XdbfHeader));
  write_ptr += sizeof(XdbfHeader);

  // Entries in XDBF are sorted by section lowest-to-highest
  std::vector<const Entry*> entries = GetSortedEntries();

  uint8_t* row = write_ptr;
  for (const auto& entry : entries) {
    memcpy(row, &entry->info, sizeof(XdbfEntry));
    row += sizeof(XdbfEntry);
  }
  write_ptr += size_t(entry_count) * sizeof(XdbfEntry);

  row = write_ptr;
  for (const auto& entry : free_entries_) {
    memcpy(row, &entry, sizeof(XdbfFileLoc));
    row += sizeof(XdbfFileLoc);
  }
  write_ptr += size_t(free_count) * sizeof(XdbfFileLoc);

  // Entries data
  for (const auto& entry : entries) {
    if (entry->data.empty()) {
      continue;
    }

    memcpy(write_ptr + entry->info.offset, entry->data.data(),
           entry->data.size());
  }
  return data;
}

bool GpdInfo::IsSyncEntry(const Entry* const entry) {
  return entry->info.id == 0x100000000 || entry->info.id == 0x200000000;
}

bool GpdInfo::IsEntryOfSection(const Entry* const entry,
                               const GpdSection section) {
  return entry->info.section == static_cast<uint16_t>(section);
}

void GpdInfo::UpsertEntry(Entry* updated_entry) {
  auto entry = GetEntry(updated_entry->info.section, updated_entry->info.id);
  if (entry) {
    DeleteEntry(entry);
  }
  InsertEntry(updated_entry);
}

uint32_t GpdInfo::FindFreeLocation(const uint32_t entry_size) {
  // The last free entry marks the end of the data. A file that failed to load
  // left none.
  if (free_entries_.empty()) {
    AppendEndMarker(CalculateEntriesSize());
  }

  // A gap of exactly this size is used up. The end marker is never removed.
  auto itr = std::ranges::find_if(
      free_entries_.begin(), free_entries_.end() - 1,
      [entry_size](XdbfFileLoc entry) { return entry.size == entry_size; });

  if (itr != free_entries_.end() - 1) {
    const uint32_t offset = itr->offset;
    free_entries_.erase(itr);
    return offset;
  }

  // Else the first that is larger, the end marker at the latest.
  itr = std::ranges::find_if(free_entries_, [entry_size](XdbfFileLoc entry) {
    return entry.size >= entry_size;
  });
  if (itr == free_entries_.end()) {
    // Nothing is left below 4 GiB. Serialize() refuses such a file.
    return free_entries_.back().offset;
  }

  const uint32_t offset = itr->offset;
  itr->offset += entry_size;
  itr->size -= entry_size;

  return offset;
}

void GpdInfo::SyncCounts() {
  header_.entry_used = static_cast<uint32_t>(entries_.size());
  header_.free_used = static_cast<uint32_t>(free_entries_.size());
  const uint32_t entry_count = xe_xdbf_table_count(
      header_.entry_count, header_.entry_used, base_entry_count);
  const uint32_t free_count = xe_xdbf_table_count(
      header_.free_count, header_.free_used, base_entry_count);
  if (entry_count) {
    header_.entry_count = entry_count;
  }
  if (free_count) {
    header_.free_count = free_count;
  }
}

void GpdInfo::InsertEntry(Entry* entry) {
  entry->info.offset = FindFreeLocation(entry->info.size);

  entries_.push_back(*entry);

  SyncCounts();
}

void GpdInfo::DeleteEntry(const Entry* entry) {
  // Don't really remove entry. Just remove entry in the entry table.
  MarkSpaceAsFree(entry->info.offset, entry->info.size);

  auto itr = std::ranges::find_if(entries_, [entry](const Entry& first) {
    return entry->info.section == first.info.section &&
           first.info.id == entry->info.id;
  });

  if (itr != entries_.end()) {
    entries_.erase(itr);
  }
  SyncCounts();
}

std::vector<const Entry*> GpdInfo::GetSortedEntries() const {
  std::vector<const Entry*> sorted_entries;

  for (auto& entry : entries_) {
    sorted_entries.push_back(&entry);
  }

  std::ranges::sort(sorted_entries,
                    [](const Entry* first, const Entry* second) {
                      if (first->info.section == second->info.section) {
                        return first->info.id < second->info.id;
                      }
                      return first->info.section < second->info.section;
                    });

  return sorted_entries;
}

void GpdInfo::ReallocateEntry(Entry* entry, uint32_t required_size) {
  MarkSpaceAsFree(entry->info.offset, entry->info.size);

  // Now find new location for out entry
  entry->info.size = required_size;
  entry->info.offset = FindFreeLocation(required_size);
  SyncCounts();
}

void GpdInfo::MarkSpaceAsFree(uint32_t offset, uint32_t size) {
  if (!size) {
    return;
  }
  XdbfFileLoc loc;
  loc.size = size;
  loc.offset = offset;

  free_entries_.emplace(free_entries_.begin(), loc);
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
