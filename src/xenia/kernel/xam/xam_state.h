/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XAM_STATE_H_
#define XENIA_KERNEL_XAM_XAM_STATE_H_

#include <memory>
#include <span>
#include "libretro/core_ui_queue.h"

#include "xenia/kernel/xam/app_manager.h"
#include "xenia/kernel/xam/content_manager.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/user_tracker.h"
#include "xenia/kernel/xam/xam.h"
#include "xenia/kernel/xam/xdbf/spa_info.h"

namespace xe {
class Emulator;
};

namespace xe {
namespace kernel {
class KernelState;
}
}  // namespace xe

namespace xe {
namespace kernel {
namespace xam {

class XamState {
 public:
  XamState(Emulator* emulator, KernelState* kernel_state);
  ~XamState() = default;

  AppManager* app_manager() const { return app_manager_.get(); }
  ContentManager* content_manager() const { return content_manager_.get(); }
  ProfileManager* profile_manager() const { return profile_manager_.get(); }

  UserTracker* user_tracker() const { return user_tracker_.get(); }
  // Null for a title without one.
  const SpaInfo* spa_info() const { return spa_info_.get(); }

  UserProfile* GetUserProfile(uint32_t user_index) const;
  UserProfile* GetUserProfile(uint64_t xuid) const;
  UserProfile* GetUserProfileLive(uint64_t xuid) const;

  bool IsUserSignedIn(uint32_t user_index) const;
  bool IsUserSignedIn(uint64_t xuid) const;

  // On the launch of a title, with the SPA it has or none.
  void LoadTitleSpa(uint32_t title_id, std::span<const uint8_t> file);
  // The SPA of a download, which is the title's if it is newer.
  void UpdateSpa(std::span<const uint8_t> file);

  void SetContentRegisterCallback(uint32_t callback);

  bool IsUIActive() const { return xe_ui_queue_active(ui_notifications_.get()) != 0; }
  xe_ui_queue* ui_notifications() const { return ui_notifications_.get(); }
  void AdvanceUiNotifications(double fps);

  // The guest address of a language's locale name, or 0 for a number that is
  // no language's: the number is the title's.
  uint32_t GetLanguageFallbackAddress(uint32_t index) const {
    return index < language_fallback_address_.size()
               ? language_fallback_address_[index]
               : 0;
  }

  uint32_t GetLanguageTypefacePatch(uint32_t language) const;

  uint32_t GetIptvNameAddress() const { return iptv_name_address_; }

  X_DASH_APP_INFO dash_app_info_ = {};
  uint32_t dash_backstack_nodes_count_ = 0;
  // Of the record XamGetOnlineSchema gives, once it is made.
  uint32_t online_schema_address_ = 0;
  X_DASH_BACKSTACK_DATA dash_backstack_data_[2] = {};
  uint32_t content_register_callback = 0;

  std::unique_ptr<xe_ui_queue, decltype(&xe_ui_queue_free)> ui_notifications_{
      xe_ui_queue_new(), &xe_ui_queue_free};

 private:
  void SetSpa(std::unique_ptr<SpaInfo> spa);
  void LoadLanguageLocaleFallback();
  void LoadLanguageTypefacePatch();
  void LoadIptvServiceName();

  KernelState* kernel_state_;

  std::unique_ptr<AppManager> app_manager_;
  std::unique_ptr<ContentManager> content_manager_;
  std::unique_ptr<UserTracker> user_tracker_;
  std::unique_ptr<ProfileManager> profile_manager_;

  std::unique_ptr<SpaInfo> spa_info_;
  // The one before it, which a call of another thread may still be reading.
  std::unique_ptr<SpaInfo> old_spa_info_;

  // Custom XAM stuff
  std::array<uint32_t, 0x12> language_fallback_address_{};
  std::array<uint32_t, 0x7> language_type_face_patch_{};
  uint32_t iptv_name_address_{};
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif
