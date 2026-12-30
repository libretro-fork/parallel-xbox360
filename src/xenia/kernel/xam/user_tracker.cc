/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/emulator.h"
#include "libretro/core_clock.h"
#include "xenia/kernel/xam/user_profile.h"

#include <algorithm>
#include "third_party/fmt/include/fmt/format.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xam/user_data.h"
#include "xenia/kernel/xam/user_property.h"
#include "xenia/kernel/xam/user_settings.h"
#include "xenia/kernel/xam/user_tracker.h"
#include "xenia/kernel/xam/xdbf/gpd_info.h"
#include "xenia/kernel/xconfig.h"

namespace xe {
namespace kernel {
namespace xam {

bool UserTracker::IsUserTracked(uint64_t xuid) const {
  return tracked_xuids_.Find(xuid) != tracked_xuids_.count();
}

bool UserTracker::AddUser(uint64_t xuid) {
  if (IsUserTracked(xuid) || !tracked_xuids_.Push(xuid)) {
    XELOGW("{}: User is already on tracking list!", __func__);
    return false;
  }
  if (auto user = kernel_state()->xam_state()->GetUserProfile(xuid)) {
    UpdateTitle(user);
  }
  return true;
}

bool UserTracker::RemoveUser(uint64_t xuid) {
  const uint32_t index = tracked_xuids_.Find(xuid);
  if (index == tracked_xuids_.count()) {
    XELOGW("{}: User is not on tracking list!", __func__);
    return false;
  }
  tracked_xuids_.Remove(index);
  if (auto user = kernel_state()->xam_state()->GetUserProfile(xuid)) {
    user->WriteGpds();
  }
  return true;
}

void UserTracker::UpdateSpaInfo(const SpaInfo* spa_info) {
  spa_data_ = spa_info;
  for (uint32_t i = 0; i < tracked_xuids_.count(); ++i) {
    if (auto user =
            kernel_state()->xam_state()->GetUserProfile(tracked_xuids_[i])) {
      UpdateTitle(user);
    }
  }
}

void UserTracker::UpdateTitle(UserProfile* user) {
  if (!spa_data_) {
    return;
  }
  const uint32_t title_id = spa_data_->title_id();
  const bool played =
      spa_data_->include_in_profile() && !spa_data_->is_system_app();

  GpdInfoProfile& dashboard = user->dashboard_gpd_;
  auto title_info = dashboard.GetTitleInfo(title_id);
  const auto achievements = spa_data_->achievements();
  if (played) {
    if (!title_info) {
      dashboard.AddTitle(title_id, xe::to_utf16(spa_data_->title_name()),
                         static_cast<uint32_t>(achievements.size()),
                         spa_data_->total_gamerscore());
      UpdateSettingValue(dashboard,
                         UserSettingId::XPROFILE_GAMERCARD_TITLES_PLAYED, 1);
      title_info = dashboard.GetTitleInfo(title_id);
    }
    if (title_info) {
      title_info->last_played = xe_guest_system_time();
      dashboard.Changed();
    }
  }
  // If the count of achievements doesn't match then the gamerscore won't
  // either.
  if (title_info && title_info->achievements_count < achievements.size()) {
    title_info->achievements_count = static_cast<uint32_t>(achievements.size());
    title_info->gamerscore_total = spa_data_->total_gamerscore();
    dashboard.Changed();
  }

  GpdInfoTitle* gpd =
      played ? user->MakeTitleGpd(title_id) : user->GetTitleGpd(title_id);
  if (gpd) {
    const auto language = spa_data_->GetExistingLanguage(
        static_cast<XLanguage>(kernel_state()->xconfig()->ReadSetting<uint32_t>(
            kernel::XCONFIG_USER_CATEGORY, kernel::XCONFIG_USER_LANGUAGE)));
    for (const AchievementTableEntry& entry : achievements) {
      if (gpd->HasAchievement(entry.id)) {
        continue;
      }
      AchievementDetails details;
      details.id = entry.id;
      details.label =
          xe::to_utf16(spa_data_->GetString(language, entry.label_id));
      details.description =
          xe::to_utf16(spa_data_->GetString(language, entry.description_id));
      details.unachieved =
          xe::to_utf16(spa_data_->GetString(language, entry.unachieved_id));
      details.image_id = entry.image_id;
      details.gamerscore = entry.gamerscore;
      details.flags = entry.flags;
      gpd->AddAchievement(details);
    }
    gpd->AddImage(kXdbfIdTitle, spa_data_->title_icon());
    gpd->AddString(kXdbfIdTitle, xe::to_utf16(spa_data_->title_name()));

    // The images of the achievements that are unlocked.
    for (const AchievementTableEntry& entry : achievements) {
      const auto achievement = gpd->GetAchievementEntry(entry.id);
      if (achievement && achievement->is_achievement_unlocked()) {
        const uint32_t image_id = achievement->image_id;
        gpd->AddImage(image_id, spa_data_->GetIcon(image_id));
      }
    }
  }
  user->WriteGpds();
}

bool UserTracker::UnlockAchievement(uint64_t xuid, uint32_t achievement_id) {
  auto user = IsUserTracked(xuid)
                  ? kernel_state()->xam_state()->GetUserProfile(xuid)
                  : nullptr;
  if (!user || !spa_data_) {
    return false;
  }

  const auto spa_achievement = spa_data_->GetAchievement(achievement_id);
  if (!spa_achievement) {
    XELOGW("{}: Achievement {} is not in the title's SPA.", __func__,
           achievement_id);
    return false;
  }

  GpdInfoProfile& dashboard = user->dashboard_gpd_;
  const auto title_info = dashboard.GetTitleInfo(spa_data_->title_id());
  const auto title_gpd = user->GetTitleGpd(spa_data_->title_id());
  const auto achievement =
      title_gpd ? title_gpd->GetAchievementEntry(achievement_id) : nullptr;
  if (!title_info || !achievement || achievement->is_achievement_unlocked()) {
    return false;
  }

  achievement->flags =
      achievement->flags | static_cast<uint32_t>(AchievementFlags::kAchieved);
  achievement->unlock_time = xe_guest_system_time();
  title_gpd->Changed();
  title_info->achievements_unlocked++;
  title_info->gamerscore_earned += spa_achievement->gamerscore;
  dashboard.Changed();

  XELOGI("Player: {} Unlocked Achievement: {} ({}G)", user->name(),
         spa_data_->GetString(spa_data_->default_language(),
                              spa_achievement->label_id),
         spa_achievement->gamerscore.get());

  const int32_t gamerscore = achievement->gamerscore;
  title_gpd->AddImage(spa_achievement->image_id,
                      spa_data_->GetIcon(spa_achievement->image_id));
  UpdateSettingValue(dashboard, UserSettingId::XPROFILE_GAMERCARD_CRED,
                     gamerscore);
  UpdateSettingValue(dashboard,
                     UserSettingId::XPROFILE_GAMERCARD_ACHIEVEMENTS_EARNED, 1);
  UpdateSettingValue(*title_gpd,
                     UserSettingId::XPROFILE_GAMERCARD_TITLE_CRED_EARNED,
                     gamerscore);
  UpdateSettingValue(
      *title_gpd, UserSettingId::XPROFILE_GAMERCARD_TITLE_ACHIEVEMENTS_EARNED,
      1);
  user->WriteGpds();
  return true;
}

bool UserTracker::HasPlayed(uint64_t xuid, uint32_t title_id) const {
  auto user = IsUserTracked(xuid)
                  ? kernel_state()->xam_state()->GetUserProfile(xuid)
                  : nullptr;
  return user && user->dashboard_gpd_.GetTitleInfo(title_id) &&
         user->GetTitleGpd(title_id);
}

std::vector<TitleInfo> UserTracker::GetPlayedTitles(uint64_t xuid) const {
  std::vector<TitleInfo> played_titles;
  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return played_titles;
  }

  user->dashboard_gpd_.VisitTitles([&](const X_XDBF_GPD_TITLE_PLAYED& record) {
    if (record.include_in_enumerator()) {
      played_titles.push_back(
          {record, user->dashboard_gpd_.GetTitleName(record.title_id)});
    }
  });

  // The last played first.
  const auto last_played = [](const TitleInfo& title) {
    const X_FILETIME& time = title.record.last_played;
    return time.is_valid()
               ? uint64_t(time.high_part) << 32 | uint64_t(time.low_part)
               : 0;
  };
  std::ranges::sort(played_titles, std::ranges::greater(), last_played);
  return played_titles;
}

std::vector<AchievementDetails> UserTracker::GetUserTitleAchievements(
    uint64_t xuid, uint32_t title_id) const {
  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  const auto gpd = user ? user->GetTitleGpd(title_id) : nullptr;
  return gpd ? gpd->GetAchievements() : std::vector<AchievementDetails>();
}

void UserTracker::AddProperty(const uint64_t xuid, const Property* property) {
  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return;
  }

  // A title need not have an SPA, and then has no properties to match.
  if (!spa_data_) {
    return;
  }

  const auto property_id = property->GetPropertyId();

  if (property->IsContext()) {
    const auto context_data = spa_data_->GetContext(property_id.value);
    if (!context_data) {
      return;
    }
  } else {
    const auto property_data = spa_data_->GetProperty(property_id.value);
    if (!property_data) {
      return;
    }
  }

  auto entry = std::ranges::find_if(
      user->properties_, [property_id](const Property& property_data) {
        return property_data.GetPropertyId().value == property_id.value;
      });

  if (entry != user->properties_.end()) {
    *entry = *property;
    return;
  }

  user->properties_.push_back(*property);
}

X_STATUS UserTracker::GetProperty(const uint64_t xuid, uint32_t* property_size,
                                  XUSER_PROPERTY* property) {
  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return X_E_NOTFOUND;
  }

  *property_size = 0;
  const auto& property_id = property->property_id;

  const auto entry = std::ranges::find_if(
      std::as_const(user->properties_),
      [property_id](const Property& property_data) {
        return property_data.GetPropertyId().value == property_id;
      });

  if (entry == user->properties_.cend()) {
    return X_E_INVALIDARG;
  }

  if (entry->requires_additional_data()) {
    if (!property->data.data.binary.ptr) {
      return X_E_INVALIDARG;
    }
  }

  *property_size = static_cast<uint32_t>(entry->get_data_size());
  entry->WriteToGuest(property);
  return X_E_SUCCESS;
}

const Property* UserTracker::GetProperty(const uint64_t xuid,
                                         const uint32_t id) const {
  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return nullptr;
  }

  const auto entry = std::ranges::find_if(
      std::as_const(user->properties_), [id](const Property& property_data) {
        return property_data.GetPropertyId().value == id;
      });

  if (entry == user->properties_.cend()) {
    return nullptr;
  }

  return &(*entry);
}

std::optional<UserSetting> UserTracker::GetGpdSetting(
    UserProfile* user, uint32_t title_id, uint32_t setting_id) const {
  for (const GpdInfo* gpd :
       {user->GetGpd(title_id), static_cast<GpdInfo*>(&user->dashboard_gpd_)}) {
    if (const auto setting = gpd ? gpd->GetSetting(setting_id) : nullptr) {
      return std::make_optional<UserSetting>(setting,
                                             gpd->GetSettingData(setting_id));
    }
  }
  return std::nullopt;
}

std::optional<UserSetting> UserTracker::GetSetting(UserProfile* user,
                                                   uint32_t title_id,
                                                   uint32_t setting_id) const {
  auto gpd_setting = GetGpdSetting(user, title_id, setting_id);
  if (gpd_setting) {
    return gpd_setting.value();
  }

  return UserSetting::GetDefaultSetting(setting_id);
}

bool UserTracker::GetUserSetting(uint64_t xuid, uint32_t title_id,
                                 uint32_t setting_id,
                                 X_USER_PROFILE_SETTING* setting_ptr,
                                 uint32_t& extended_data_address) const {
  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return false;
  }

  auto setting = GetSetting(user, title_id, setting_id);
  if (!setting) {
    return false;
  }
  setting_ptr->setting_id = setting_id;
  setting_ptr->source = setting->get_setting_source();

  setting->WriteToGuest(setting_ptr, extended_data_address);
  return true;
}

std::pair<uint32_t, uint32_t> UserTracker::GetUserSubscriptionData(
    UserProfile* user) const {
  std::pair<uint32_t, uint32_t> data;
  if (const auto setting = GetSetting(
          user, kDashboardID,
          static_cast<uint32_t>(
              UserSettingId::XPROFILE_SUBSCRIPTION_TYPE_LENGTH_IN_MONTHS))) {
    data.first = setting->get_int32();
  } else {
    data.first = 0;
  }

  if (const auto setting =
          GetSetting(user, kDashboardID,
                     static_cast<uint32_t>(
                         UserSettingId::XPROFILE_SUBSCRIPTION_PAYMENT_TYPE))) {
    data.second = setting->get_int32();
  } else {
    data.second = 0;
  }

  return data;
}

void UserTracker::UpdateContext(uint64_t xuid, uint32_t id, uint32_t value) {
  if (!IsUserTracked(xuid)) {
    return;
  }

  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return;
  }

  const auto context_data = spa_data_ ? spa_data_->GetContext(id) : nullptr;
  if (!context_data) {
    return;
  }

  if (value > context_data->max_value) {
    return;
  }

  const auto entry = std::ranges::find_if(
      user->properties_, [id](const Property& property_data) {
        return property_data.IsContext() &&
               property_data.GetPropertyId().value == id;
      });

  if (entry != user->properties_.cend()) {
    *entry = Property(id, value);
    return;
  }

  user->properties_.push_back(Property(id, value));
}

std::optional<uint32_t> UserTracker::GetUserContext(uint64_t xuid,
                                                    uint32_t id) const {
  if (!IsUserTracked(xuid)) {
    return std::nullopt;
  }

  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return std::nullopt;
  }

  const auto context_data = spa_data_ ? spa_data_->GetContext(id) : nullptr;
  if (!context_data) {
    return std::nullopt;
  }

  const auto entry = std::ranges::find_if(
      std::as_const(user->properties_), [id](const Property& property_data) {
        return property_data.get_type() == X_USER_DATA_TYPE::CONTEXT &&
               property_data.GetPropertyId().value == id;
      });

  if (entry == user->properties_.cend()) {
    return std::nullopt;
  }

  return entry->get_data()->data.u32;
}

void UserTracker::UpdateSettingValue(GpdInfo& gpd, UserSettingId setting_id,
                                     int32_t difference) {
  const auto setting = gpd.GetSetting(static_cast<uint32_t>(setting_id));
  const UserSetting changed(
      setting_id, (setting ? int32_t(setting->base_data.s32) : 0) + difference);
  gpd.UpsertSetting(&changed);
}

void UserTracker::UpsertSetting(uint64_t xuid, uint32_t title_id,
                                const UserSetting* setting) {
  if (!IsUserTracked(xuid)) {
    return;
  }

  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return;
  }

  // Sometimes games like to ignore providing expicitly title_id, so we need to
  // check it.
  if (!title_id) {
    title_id = spa_data_ ? spa_data_->title_id() : kernel_state()->title_id();
  }

  GpdInfo* info = user->GetGpd(title_id);
  if (!info) {
    return;
  }

  info->UpsertSetting(setting);
  user->WriteGpds();
}
std::span<const uint8_t> UserTracker::GetIcon(uint64_t xuid, uint32_t title_id,
                                              XTileType tile_type,
                                              uint64_t tile_id) const {
  auto user = kernel_state()->xam_state()->GetUserProfile(xuid);
  if (!user) {
    return {};
  }

  if (!title_id) {
    if (kernel_state()->emulator()->is_title_open()) {
      title_id = kernel_state()->title_id();
    }
  }

  switch (tile_type) {
    case XTileType::kAchievement: {
      if (title_id == kernel_state()->title_id()) {
        if (!spa_data_) {
          return {};
        }
        return spa_data_->GetIcon(tile_id);
      } else {
        const auto gpd = user->GetGpd(title_id);
        if (!gpd) {
          return {};
        }

        return gpd->GetImage(tile_id);
      }
    }
    case XTileType::kGameIcon: {
      const auto gpd = user->GetGpd(title_id);
      if (!gpd) {
        return {};
      }

      return gpd->GetImage(tile_id);
    }
    case XTileType::kGamerTile:
    case XTileType::kGamerTileSmall:
    case XTileType::kLocalGamerTile:
    case XTileType::kLocalGamerTileSmall:
    case XTileType::kPersonalGamerTile:
    case XTileType::kPersonalGamerTileSmall:
      return user->GetProfileIcon(tile_type);

    default:
      XELOGW("{}: Unsupported tile_type: {:08X} for title: {:08X} Id: {:16X}",
             __func__, static_cast<uint32_t>(tile_type), title_id, tile_id);
  }

  return {};
}
}  // namespace xam
}  // namespace kernel
}  // namespace xe
