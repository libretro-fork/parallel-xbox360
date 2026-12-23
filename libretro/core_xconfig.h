#ifndef XENIA_LIBRETRO_CORE_XCONFIG_H_
#define XENIA_LIBRETRO_CORE_XCONFIG_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_inline.h>

/* The console's configuration store as a title sees it: a setting is a
 * category and a number, and its value a few big-endian bytes. The values
 * that can differ are the host's, held in xe_xconfig_values; the rest are
 * what a retail console with nothing restricted has. Which setting a title
 * asks for, the bytes it writes and how many it says there are, are the
 * title's. */

/* The longest setting, the parental control hint. */
#define XE_XCONFIG_SETTING_MAX 0x40

#define XE_XCONFIG_SECURED 0x02
#define XE_XCONFIG_USER 0x03
#define XE_XCONFIG_CONSOLE 0x07

#define XE_XCONFIG_SECURED_AV_REGION 0x02

#define XE_XCONFIG_USER_LANGUAGE 0x09
#define XE_XCONFIG_USER_VIDEO_FLAGS 0x0A
#define XE_XCONFIG_USER_AUDIO_FLAGS 0x0B
#define XE_XCONFIG_USER_RETAIL_FLAGS 0x0C
#define XE_XCONFIG_USER_COUNTRY 0x0E
#define XE_XCONFIG_USER_PC_FLAGS 0x0F
#define XE_XCONFIG_USER_AV_COMPONENT_SCREENSZ 0x14
#define XE_XCONFIG_USER_AV_VGA_SCREENSZ 0x15
#define XE_XCONFIG_USER_PC_GAME 0x16
#define XE_XCONFIG_USER_PC_PASSWORD 0x17
#define XE_XCONFIG_USER_PC_MOVIE 0x18
#define XE_XCONFIG_USER_PC_GAME_RATING 0x19
#define XE_XCONFIG_USER_PC_MOVIE_RATING 0x1A
#define XE_XCONFIG_USER_PC_HINT 0x1B
#define XE_XCONFIG_USER_PC_HINT_ANSWER 0x1C
#define XE_XCONFIG_USER_MUSIC_VOLUME 0x1F
#define XE_XCONFIG_USER_ARCADE_FLAGS 0x21
#define XE_XCONFIG_USER_PC_VERSION 0x22
#define XE_XCONFIG_USER_PC_TV 0x23
#define XE_XCONFIG_USER_PC_TV_RATING 0x24
#define XE_XCONFIG_USER_PC_EXPLICIT_VIDEO 0x25
#define XE_XCONFIG_USER_PC_EXPLICIT_VIDEO_RATING 0x26
#define XE_XCONFIG_USER_PC_UNRATED_VIDEO 0x27
#define XE_XCONFIG_USER_PC_UNRATED_VIDEO_RATING 0x28
#define XE_XCONFIG_USER_VIDEO_OUTPUT_BLACK_LEVELS 0x29

#define XE_XCONFIG_CONSOLE_SCREEN_SAVER 0x01
#define XE_XCONFIG_CONSOLE_AUTO_SHUT_OFF 0x02
#define XE_XCONFIG_CONSOLE_CAMERA_SETTINGS 0x04
#define XE_XCONFIG_CONSOLE_KEYBOARD_LAYOUT 0x07

#define XE_XCONFIG_AV_NTSCM 0x00400100u
#define XE_XCONFIG_AV_NTSCJ 0x00400200u
#define XE_XCONFIG_AV_PAL 0x00400400u
#define XE_XCONFIG_AV_PAL_50 0x00800300u

#define XE_XCONFIG_VIDEO_WIDESCREEN 0x00010000u
#define XE_XCONFIG_RETAIL_DASHBOARD_INITIALIZED 0x00000040u
#define XE_XCONFIG_RETAIL_KINECT_INITIALIZED 0x20000000u

/* Languages are numbered from 1; this is one past the last. */
#define XE_XCONFIG_LANGUAGES 18

/* What a write changed, for the caller to keep. */
#define XE_XCONFIG_CHANGED_LANGUAGE 0x01u
#define XE_XCONFIG_CHANGED_COUNTRY 0x02u
#define XE_XCONFIG_CHANGED_VIDEO_STANDARD 0x04u
#define XE_XCONFIG_CHANGED_PAL_50 0x08u
#define XE_XCONFIG_CHANGED_WIDESCREEN 0x10u
#define XE_XCONFIG_CHANGED_AUDIO 0x20u
#define XE_XCONFIG_CHANGED_KINECT 0x40u
#define XE_XCONFIG_CHANGED_VOLUME 0x80u

struct xe_xconfig_values {
  int32_t language;
  int32_t country;
  /* 1 NTSC-M, 2 NTSC-J, 3 PAL; anything else is no region. */
  int32_t video_standard;
  /* Music volume, 0 to 100. */
  int32_t volume;
  uint32_t audio_flags;
  /* The index of the display resolution, as the video option numbers it. */
  uint32_t display_resolution;
  int pal_50;
  int widescreen;
  int kinect;
};

static INLINE void xe_xconfig_put32(uint8_t *out, uint32_t value) {
  out[0] = (uint8_t)(value >> 24);
  out[1] = (uint8_t)(value >> 16);
  out[2] = (uint8_t)(value >> 8);
  out[3] = (uint8_t)value;
}

static INLINE void xe_xconfig_put16(uint8_t *out, uint32_t value) {
  out[0] = (uint8_t)(value >> 8);
  out[1] = (uint8_t)value;
}

static INLINE uint32_t xe_xconfig_get32(const uint8_t *in) {
  return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
         ((uint32_t)in[2] << 8) | (uint32_t)in[3];
}

/* Width in the high half and height in the low, for a component cable. Zero
 * for a resolution such a cable does not carry. */
static INLINE uint32_t xe_xconfig_component_size(uint32_t resolution) {
  switch (resolution) {
    case 0: return 0x028001E0u;  /* 640x480 */
    case 8: return 0x050002D0u;  /* 1280x720 */
    case 16: return 0x07800438u; /* 1920x1080 */
    default: return 0;
  }
}

/* The same for a VGA cable. */
static INLINE uint32_t xe_xconfig_vga_size(uint32_t resolution) {
  switch (resolution) {
    case 0: return 0x028001E0u;  /* 640x480 */
    case 5: return 0x035001E0u;  /* 848x480 */
    case 6: return 0x04000300u;  /* 1024x768 */
    case 8: return 0x050002D0u;  /* 1280x720 */
    case 9: return 0x05000300u;  /* 1280x768 */
    case 11: return 0x05000400u; /* 1280x1024 */
    case 12: return 0x05500300u; /* 1360x768 */
    case 13: return 0x05A00384u; /* 1440x900 */
    case 14: return 0x0690041Au; /* 1680x1050 */
    case 16: return 0x07800438u; /* 1920x1080 */
    default: return 0;
  }
}

/* Writes the setting's bytes to @out, which holds XE_XCONFIG_SETTING_MAX,
 * and returns how many there are. Returns 0, with nothing written, for a
 * setting the core does not have. */
static INLINE unsigned xe_xconfig_read(const struct xe_xconfig_values *values,
    unsigned category, unsigned setting, uint8_t *out) {
  switch (category) {
    case XE_XCONFIG_SECURED:
      if (setting == XE_XCONFIG_SECURED_AV_REGION) {
        uint32_t region = 0;
        if (values->video_standard == 1)
          region = XE_XCONFIG_AV_NTSCM;
        else if (values->video_standard == 2)
          region = XE_XCONFIG_AV_NTSCJ;
        else if (values->video_standard == 3)
          region = values->pal_50 ? XE_XCONFIG_AV_PAL_50 : XE_XCONFIG_AV_PAL;
        xe_xconfig_put32(out, region);
        return 4;
      }
      break;
    case XE_XCONFIG_USER:
      switch (setting) {
        case 0x01: case 0x02: case 0x03: case 0x04:
        case 0x05: case 0x06: case 0x07:
          /* The time zone: UTC, no daylight saving. */
          xe_xconfig_put32(out, 0);
          return 4;
        case XE_XCONFIG_USER_LANGUAGE:
          xe_xconfig_put32(out, (uint32_t)values->language);
          return 4;
        case XE_XCONFIG_USER_VIDEO_FLAGS:
          xe_xconfig_put32(out,
              values->widescreen ? XE_XCONFIG_VIDEO_WIDESCREEN : 0);
          return 4;
        case XE_XCONFIG_USER_AUDIO_FLAGS:
          xe_xconfig_put32(out, values->audio_flags);
          return 4;
        case XE_XCONFIG_USER_RETAIL_FLAGS:
          xe_xconfig_put32(out, XE_XCONFIG_RETAIL_DASHBOARD_INITIALIZED |
              (values->kinect ? XE_XCONFIG_RETAIL_KINECT_INITIALIZED : 0));
          return 4;
        case XE_XCONFIG_USER_COUNTRY:
          out[0] = (uint8_t)values->country;
          return 1;
        case XE_XCONFIG_USER_PC_FLAGS:
          /* Live allowed, and creating a membership. */
          out[0] = 0x03;
          return 1;
        case XE_XCONFIG_USER_AV_COMPONENT_SCREENSZ:
          xe_xconfig_put32(out,
              xe_xconfig_component_size(values->display_resolution));
          return 4;
        case XE_XCONFIG_USER_AV_VGA_SCREENSZ:
          xe_xconfig_put32(out,
              xe_xconfig_vga_size(values->display_resolution));
          return 4;
        case XE_XCONFIG_USER_PC_GAME:
        case XE_XCONFIG_USER_PC_MOVIE:
        case XE_XCONFIG_USER_PC_TV:
        case XE_XCONFIG_USER_PC_EXPLICIT_VIDEO:
        case XE_XCONFIG_USER_PC_UNRATED_VIDEO:
          /* Nothing restricted. */
          xe_xconfig_put32(out, 0xFF);
          return 4;
        case XE_XCONFIG_USER_PC_PASSWORD:
        case XE_XCONFIG_USER_PC_GAME_RATING:
        case XE_XCONFIG_USER_PC_MOVIE_RATING:
        case XE_XCONFIG_USER_ARCADE_FLAGS:
        case XE_XCONFIG_USER_PC_TV_RATING:
        case XE_XCONFIG_USER_PC_EXPLICIT_VIDEO_RATING:
        case XE_XCONFIG_USER_PC_UNRATED_VIDEO_RATING:
          xe_xconfig_put32(out, 0);
          return 4;
        case XE_XCONFIG_USER_PC_HINT:
          memset(out, 0, 0x40);
          return 0x40;
        case XE_XCONFIG_USER_PC_HINT_ANSWER:
          memset(out, 0, 0x20);
          return 0x20;
        case XE_XCONFIG_USER_PC_VERSION:
          xe_xconfig_put32(out, 1);
          return 4;
        case XE_XCONFIG_USER_VIDEO_OUTPUT_BLACK_LEVELS:
          /* Normal. */
          xe_xconfig_put32(out, 0x300);
          return 4;
        case XE_XCONFIG_USER_MUSIC_VOLUME: {
          float volume = (float)values->volume / 100.0f;
          uint32_t bits;
          memcpy(&bits, &volume, sizeof(bits));
          xe_xconfig_put32(out, bits);
          return 4;
        }
        default:
          break;
      }
      break;
    case XE_XCONFIG_CONSOLE:
      switch (setting) {
        case XE_XCONFIG_CONSOLE_SCREEN_SAVER:
          /* Off. */
          xe_xconfig_put16(out, 0x1000);
          return 2;
        case XE_XCONFIG_CONSOLE_AUTO_SHUT_OFF:
        case XE_XCONFIG_CONSOLE_KEYBOARD_LAYOUT:
          xe_xconfig_put16(out, 0);
          return 2;
        case XE_XCONFIG_CONSOLE_CAMERA_SETTINGS:
          xe_xconfig_put32(out, 1);
          return 4;
        default:
          break;
      }
      break;
    default:
      break;
  }
  return 0;
}

/* Takes a title's write of @size bytes at @in and returns the
 * XE_XCONFIG_CHANGED_ bits of what is now different in @values. Returns 0,
 * with nothing changed, for a setting that cannot be written, for fewer
 * bytes than the setting has, and for a value the setting does not take: a
 * region or a language the console does not have, or a volume that is not a
 * number. */
static INLINE unsigned xe_xconfig_write(struct xe_xconfig_values *values,
    unsigned category, unsigned setting, const uint8_t *in, size_t size) {
  unsigned changed = 0;
  uint32_t value;
  if (!in || !size) return 0;
  if (category == XE_XCONFIG_USER && setting == XE_XCONFIG_USER_COUNTRY) {
    if (values->country != (int32_t)in[0]) {
      values->country = (int32_t)in[0];
      changed = XE_XCONFIG_CHANGED_COUNTRY;
    }
    return changed;
  }
  if (size < 4) return 0;
  value = xe_xconfig_get32(in);
  if (category == XE_XCONFIG_SECURED) {
    int32_t standard;
    int pal_50 = 0;
    if (setting != XE_XCONFIG_SECURED_AV_REGION) return 0;
    if (value == XE_XCONFIG_AV_NTSCM) {
      standard = 1;
    } else if (value == XE_XCONFIG_AV_NTSCJ) {
      standard = 2;
    } else if (value == XE_XCONFIG_AV_PAL) {
      standard = 3;
    } else if (value == XE_XCONFIG_AV_PAL_50) {
      standard = 3;
      pal_50 = 1;
    } else {
      return 0;
    }
    if (values->video_standard != standard) {
      values->video_standard = standard;
      changed |= XE_XCONFIG_CHANGED_VIDEO_STANDARD;
    }
    if (!values->pal_50 != !pal_50) {
      values->pal_50 = pal_50;
      changed |= XE_XCONFIG_CHANGED_PAL_50;
    }
    return changed;
  }
  if (category != XE_XCONFIG_USER) return 0;
  switch (setting) {
    case XE_XCONFIG_USER_LANGUAGE:
      if (!value || value >= XE_XCONFIG_LANGUAGES) return 0;
      if (values->language != (int32_t)value) {
        values->language = (int32_t)value;
        changed = XE_XCONFIG_CHANGED_LANGUAGE;
      }
      break;
    case XE_XCONFIG_USER_VIDEO_FLAGS: {
      int widescreen = (value & XE_XCONFIG_VIDEO_WIDESCREEN) != 0;
      if (!values->widescreen != !widescreen) {
        values->widescreen = widescreen;
        changed = XE_XCONFIG_CHANGED_WIDESCREEN;
      }
      break;
    }
    case XE_XCONFIG_USER_AUDIO_FLAGS:
      if (values->audio_flags != value) {
        values->audio_flags = value;
        changed = XE_XCONFIG_CHANGED_AUDIO;
      }
      break;
    case XE_XCONFIG_USER_RETAIL_FLAGS: {
      int kinect = (value & XE_XCONFIG_RETAIL_KINECT_INITIALIZED) != 0;
      if (!values->kinect != !kinect) {
        values->kinect = kinect;
        changed = XE_XCONFIG_CHANGED_KINECT;
      }
      break;
    }
    case XE_XCONFIG_USER_MUSIC_VOLUME: {
      float volume, scaled;
      int32_t percent;
      memcpy(&volume, &value, sizeof(volume));
      if (volume != volume) return 0;
      if (volume <= 0.0f) {
        percent = 0;
      } else if (volume >= 1.0f) {
        percent = 100;
      } else {
        /* To the nearest, a half going up. */
        scaled = volume * 100.0f;
        percent = (int32_t)scaled;
        if (scaled - (float)percent >= 0.5f) ++percent;
      }
      if (values->volume != percent) {
        values->volume = percent;
        changed = XE_XCONFIG_CHANGED_VOLUME;
      }
      break;
    }
    default:
      break;
  }
  return changed;
}

#endif /* XENIA_LIBRETRO_CORE_XCONFIG_H_ */
