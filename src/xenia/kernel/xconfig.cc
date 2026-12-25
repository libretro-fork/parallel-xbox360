/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xconfig.h"

#include <cstring>

#include "libretro/core_title_settings.h"
#include "libretro/core_xconfig.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"

// The console's settings are cvars, set from the core options. This class is
// what a title sees of them: reads give the guest's bytes, and writes change
// the cvar.
DEFINE_int32(user_language, 1,
             "User language ID.\n"
             "  1=en  2=ja  3=de  4=fr  5=es  6=it  7=ko  8=zh\n"
             "  9=pt 11=pl 12=ru 13=sv 14=tr 15=nb 16=nl 17=zh",
             "Console");

DEFINE_int32(user_country, 103,
             "User country ID.\n"
             "   1=AE   2=AL   3=AM   4=AR   5=AT   6=AU   7=AZ   8=BE   9=BG\n"
             "  10=BH  11=BN  12=BO  13=BR  14=BY  15=BZ  16=CA  18=CH  19=CL\n"
             "  20=CN  21=CO  22=CR  23=CZ  24=DE  25=DK  26=DO  27=DZ  28=EC\n"
             "  29=EE  30=EG  31=ES  32=FI  33=FO  34=FR  35=GB  36=GE  37=GR\n"
             "  38=GT  39=HK  40=HN  41=HR  42=HU  43=ID  44=IE  45=IL  46=IN\n"
             "  47=IQ  48=IR  49=IS  50=IT  51=JM  52=JO  53=JP  54=KE  55=KG\n"
             "  56=KR  57=KW  58=KZ  59=LB  60=LI  61=LT  62=LU  63=LV  64=LY\n"
             "  65=MA  66=MC  67=MK  68=MN  69=MO  70=MV  71=MX  72=MY  73=NI\n"
             "  74=NL  75=NO  76=NZ  77=OM  78=PA  79=PE  80=PH  81=PK  82=PL\n"
             "  83=PR  84=PT  85=PY  86=QA  87=RO  88=RU  89=SA  90=SE  91=SG\n"
             "  92=SI  93=SK  95=SV  96=SY  97=TH  98=TN  99=TR 100=TT 101=TW\n"
             " 102=UA 103=US 104=UY 105=UZ 106=VE 107=VN 108=YE 109=ZA\n",
             "Console");

DEFINE_uint32(
    audio_flag, 0x00010001,
    "Audio Mode Analog.\n"
    " 0x00000001 = Dolby Pro Logic\n"
    " 0x00000002 = Analog Mono\n"
    "Audio Mode Digital.\n"
    " 0x00000000 = Digital Stereo (choose one of the above by itself)\n"
    " 0x00010000 = Dolby Digital\n"
    " 0x00030000 = Dolby Digital with WMA PRO\n"
    "Special Flags.\n"
    " 0x00000003 = Stereo Bypass\n"
    " 0x80000000 = Low Latency\n"
    " This Config requires you to pair an analog and digitial flag together\n"
    " while digital stereo only requires an analog flag. Bonus flags are\n"
    " optional. Ex) 0x00010001\n",
    "Console");

DEFINE_bool(allow_nui_initialization, false,
            "Enable NUI initialization\n"
            " Only set true when testing kinect games. Certain games may\n"
            " require avatar implementation.",
            "Console");

DEFINE_int32(xmp_default_volume, 70,
             "Default music volume if game doesn't set it [0-100].", "Console");

DECLARE_bool(widescreen);
DECLARE_int32(video_standard);
DECLARE_bool(use_50Hz_mode);
DECLARE_uint32(internal_display_resolution);

namespace xe {
namespace kernel {

namespace {

xe_xconfig_values CurrentValues() {
  xe_xconfig_values values;
  values.language = cvars::user_language;
  values.country = cvars::user_country;
  values.video_standard = cvars::video_standard;
  values.volume = cvars::xmp_default_volume;
  values.audio_flags = cvars::audio_flag;
  values.display_resolution = cvars::internal_display_resolution;
  values.pal_50 = cvars::use_50Hz_mode;
  values.widescreen = cvars::widescreen;
  values.kinect = cvars::allow_nui_initialization;
  return values;
}

constexpr uint32_t kDefaultAudioFlags = 0x00010001;

std::filesystem::path title_folder_;

// Empty for none, and for XeFu's, which every original Xbox game would
// otherwise share.
std::filesystem::path TitleSettingsPath(uint32_t title_id) {
  if (!title_id || title_id == xe::kXeFuTitleId || title_folder_.empty()) {
    return {};
  }
  return title_folder_ / fmt::format("{:08X}.config.toml", title_id);
}

// Keeps what the running title set, for its next run. Settings that are core
// options are not kept: the option's value is what a game starts with.
void SaveTitleSetting(const char* key, uint32_t value, bool is_bool) {
  const Emulator* emulator = kernel_state()->emulator();
  const auto path =
      TitleSettingsPath(emulator ? emulator->game_config_title_id() : 0);
  if (path.empty()) {
    return;
  }
  const std::string text = xe::filesystem::ReadAllText(path);
  std::string changed(xe_title_settings_bound(text.size()), 0);
  changed.resize(xe_title_settings_set(text.data(), text.size(), key, value,
                                       is_bool, changed.data()));
  std::error_code ec;
  std::filesystem::create_directories(title_folder_, ec);
  if (!xe::filesystem::WriteAllText(path, changed)) {
    XELOGE("Failed to save {} for the title in {}", key,
           xe::path_to_utf8(path));
  }
}

}  // namespace

void XConfig::SetTitleFolder(const std::filesystem::path& folder) {
  title_folder_ = folder;
}

void XConfig::LoadTitleSettings(uint32_t title_id) {
  uint32_t kinect = 0;
  // The previous title's are not this one's.
  cvars::audio_flag = kDefaultAudioFlags;
  const auto path = TitleSettingsPath(title_id);
  std::error_code ec;
  if (!path.empty() && std::filesystem::exists(path, ec)) {
    const std::string text = xe::filesystem::ReadAllText(path);
    xe_title_settings_get(text.data(), text.size(), "audio_flag",
                          &cvars::audio_flag);
    xe_title_settings_get(text.data(), text.size(), "allow_nui_initialization",
                          &kinect);
  }
  cvars::allow_nui_initialization = kinect != 0;
}

void XConfig::ReadSetting(const X_CONFIG_CATEGORY category,
                          const uint16_t setting_id, void* buffer) {
  uint8_t scratch[XE_XCONFIG_SETTING_MAX];
  const xe_xconfig_values values = CurrentValues();
  const unsigned size = xe_xconfig_read(&values, category, setting_id, scratch);
  if (size) {
    std::memcpy(buffer, scratch, size);
  }
}

uint16_t XConfig::GetSettingSize(const X_CONFIG_CATEGORY category,
                                 const uint16_t setting_id) {
  uint8_t scratch[XE_XCONFIG_SETTING_MAX];
  const xe_xconfig_values values = CurrentValues();
  return static_cast<uint16_t>(
      xe_xconfig_read(&values, category, setting_id, scratch));
}

void XConfig::WriteSetting(const X_CONFIG_CATEGORY category,
                           const uint16_t setting_id, const void* buffer,
                           size_t buffer_size) {
  xe_xconfig_values values = CurrentValues();
  // Only what the write made different is stored: storing reads the title's
  // file and writes it again.
  const unsigned changed =
      xe_xconfig_write(&values, category, setting_id,
                       static_cast<const uint8_t*>(buffer), buffer_size);
  if (changed & XE_XCONFIG_CHANGED_LANGUAGE) {
    cvars::user_language = values.language;
  }
  if (changed & XE_XCONFIG_CHANGED_COUNTRY) {
    cvars::user_country = values.country;
  }
  if (changed & XE_XCONFIG_CHANGED_VIDEO_STANDARD) {
    cvars::video_standard = values.video_standard;
  }
  if (changed & XE_XCONFIG_CHANGED_PAL_50) {
    cvars::use_50Hz_mode = values.pal_50 != 0;
  }
  if (changed & XE_XCONFIG_CHANGED_WIDESCREEN) {
    cvars::widescreen = values.widescreen != 0;
  }
  if (changed & XE_XCONFIG_CHANGED_AUDIO) {
    cvars::audio_flag = values.audio_flags;
    SaveTitleSetting("audio_flag", values.audio_flags, false);
  }
  if (changed & XE_XCONFIG_CHANGED_KINECT) {
    cvars::allow_nui_initialization = values.kinect != 0;
    SaveTitleSetting("allow_nui_initialization", values.kinect != 0, true);
  }
  if (changed & XE_XCONFIG_CHANGED_VOLUME) {
    cvars::xmp_default_volume = values.volume;
  }
}

}  // namespace kernel
}  // namespace xe
