/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_USER_TRACKER_H_
#define XENIA_KERNEL_XAM_USER_TRACKER_H_

#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "xenia/base/fifo.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xam/user_settings.h"
#include "xenia/kernel/xam/xdbf/spa_info.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
namespace xam {

struct TitleInfo {
  X_XDBF_GPD_TITLE_PLAYED record;
  std::u16string title_name;
};

class UserTracker {
 public:
  UserTracker() = default;
  ~UserTracker() = default;

  // UserTracker specific methods
  bool AddUser(uint64_t xuid);
  bool RemoveUser(uint64_t xuid);

  // SPA related methods
  // The title's, or null. It becomes one that the users have played.
  void UpdateSpaInfo(const SpaInfo* spa_info);

  // User related methods
  // False if there is none or if it was before.
  bool UnlockAchievement(uint64_t xuid, uint32_t achievement_id);

  // Context
  void UpdateContext(uint64_t xuid, uint32_t id, uint32_t value);
  std::optional<uint32_t> GetUserContext(uint64_t xuid, uint32_t id) const;

  // Property
  void AddProperty(const uint64_t xuid, const Property* property);
  X_STATUS GetProperty(const uint64_t xuid, uint32_t* property_size,
                       XUSER_PROPERTY* property);
  const Property* GetProperty(const uint64_t xuid, const uint32_t id) const;

  // Settings
  void UpsertSetting(uint64_t xuid, uint32_t title_id,
                     const UserSetting* setting);

  std::optional<UserSetting> GetSetting(UserProfile* user, uint32_t title_id,
                                        uint32_t setting_id) const;

  bool GetUserSetting(uint64_t xuid, uint32_t title_id, uint32_t setting_id,
                      X_USER_PROFILE_SETTING* setting_ptr,
                      uint32_t& extended_data_address) const;
  std::pair<uint32_t, uint32_t> GetUserSubscriptionData(
      UserProfile* user) const;

  // Titles
  std::vector<TitleInfo> GetPlayedTitles(uint64_t xuid) const;
  bool HasPlayed(uint64_t xuid, uint32_t title_id) const;

  // Achievements
  std::vector<AchievementDetails> GetUserTitleAchievements(
      uint64_t xuid, uint32_t title_id) const;

  std::span<const uint8_t> GetIcon(uint64_t xuid, uint32_t title_id,
                                   XTileType tile_type, uint64_t tile_id) const;

 private:
  bool IsUserTracked(uint64_t xuid) const;

  static void UpdateSettingValue(GpdInfo& gpd, UserSettingId setting_id,
                                 int32_t difference);
  std::optional<UserSetting> GetGpdSetting(UserProfile* user, uint32_t title_id,
                                           uint32_t setting_id) const;

  // Puts what the SPA has and the user's GPDs do not into those.
  void UpdateTitle(UserProfile* user);

  const SpaInfo* spa_data_ = nullptr;

  Fifo<uint64_t> tracked_xuids_;
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif
