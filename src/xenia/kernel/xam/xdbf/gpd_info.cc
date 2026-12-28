/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/xdbf/gpd_info.h"

#include <algorithm>
#include <cstring>

#include "xenia/base/string_util.h"
#include "xenia/kernel/xam/user_settings.h"

namespace xe {
namespace kernel {
namespace xam {

bool GpdInfo::Load(uint8_t* file, size_t size) {
  xe_gpd_free(&gpd_);
  if (xe_gpd_load(&gpd_, file, size)) {
    return true;
  }
  xe_gpd_new(&gpd_);
  return false;
}

std::u16string GpdInfo::GetText(const xe_gpd_entry* entry, size_t at) {
  std::u16string text;
  if (!entry || entry->size <= at) {
    return text;
  }
  // By bytes, as an entry can be at an odd offset of its file.
  const uint8_t* bytes = entry->data + at;
  const size_t room = (entry->size - at) / 2;
  size_t length = 0;
  while (length < room && xe_xdbf_be16(bytes + length * 2)) {
    ++length;
  }
  text.resize(length);
  for (size_t i = 0; i < length; ++i) {
    text[i] = static_cast<char16_t>(xe_xdbf_be16(bytes + i * 2));
  }
  return text;
}

uint8_t* GpdInfo::PutText(uint8_t* out, std::u16string_view text) {
  for (const char16_t c : text) {
    *out++ = static_cast<uint8_t>(c >> 8);
    *out++ = static_cast<uint8_t>(c);
  }
  *out++ = 0;
  *out++ = 0;
  return out;
}

std::span<const uint8_t> GpdInfo::GetImage(uint64_t id) const {
  const xe_gpd_entry* entry = GetEntry(GpdSection::kImage, id, 1);
  if (!entry) {
    return {};
  }
  return {entry->data, entry->size};
}

void GpdInfo::AddImage(uint32_t id, std::span<const uint8_t> image_data) {
  if (image_data.empty() || GetEntry(GpdSection::kImage, id, 0)) {
    return;
  }
  uint8_t* data = xe_gpd_put(&gpd_, static_cast<uint32_t>(GpdSection::kImage),
                             id, static_cast<uint32_t>(image_data.size()));
  if (data) {
    std::memcpy(data, image_data.data(), image_data.size());
  }
}

const X_XDBF_GPD_SETTING_HEADER* GpdInfo::GetSetting(uint32_t id) const {
  const xe_gpd_entry* entry =
      GetEntry(GpdSection::kSetting, id, sizeof(X_XDBF_GPD_SETTING_HEADER));
  return entry ? reinterpret_cast<const X_XDBF_GPD_SETTING_HEADER*>(entry->data)
               : nullptr;
}

std::span<const uint8_t> GpdInfo::GetSettingData(uint32_t id) const {
  const xe_gpd_entry* entry =
      GetEntry(GpdSection::kSetting, id, sizeof(X_XDBF_GPD_SETTING_HEADER));
  if (!entry) {
    return {};
  }
  const auto setting =
      reinterpret_cast<const X_XDBF_GPD_SETTING_HEADER*>(entry->data);
  if (!setting->RequiresBuffer()) {
    return {};
  }
  // The declared size comes from the file, clamp it to what the entry holds
  return {entry->data + sizeof(X_XDBF_GPD_SETTING_HEADER),
          std::min(static_cast<size_t>(setting->base_data.binary.size),
                   entry->size - sizeof(X_XDBF_GPD_SETTING_HEADER))};
}

void GpdInfo::UpsertSetting(const UserSetting* setting_data) {
  const auto serialized_data = setting_data->Serialize();
  const xe_gpd_entry* known =
      GetEntry(GpdSection::kSetting, setting_data->get_setting_id(), 0);
  if (known && known->size == serialized_data.size() &&
      !std::memcmp(known->data, serialized_data.data(), known->size)) {
    return;
  }
  uint8_t* data = xe_gpd_put(&gpd_, static_cast<uint32_t>(GpdSection::kSetting),
                             setting_data->get_setting_id(),
                             static_cast<uint32_t>(serialized_data.size()));
  if (data) {
    std::memcpy(data, serialized_data.data(), serialized_data.size());
  }
}

std::u16string GpdInfo::GetString(uint32_t id) const {
  return GetText(GetEntry(GpdSection::kString, id, 0), 0);
}

void GpdInfo::AddString(uint32_t id, std::u16string_view string_data) {
  if (GetEntry(GpdSection::kString, id, 0) && GetString(id) == string_data) {
    return;
  }
  uint8_t* data = xe_gpd_put(
      &gpd_, static_cast<uint32_t>(GpdSection::kString), id,
      static_cast<uint32_t>(string_util::size_in_bytes(string_data)));
  if (data) {
    PutText(data, string_data);
  }
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
