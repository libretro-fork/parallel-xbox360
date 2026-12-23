/* libretro/core_xconfig.h: the console's settings as a title reads them, and
 * a title's writes of a value, a size or a setting that does not fit. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_xconfig.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static struct xe_xconfig_values defaults(void) {
  struct xe_xconfig_values v;
  memset(&v, 0, sizeof(v));
  v.language = 1;
  v.country = 103;
  v.video_standard = 1;
  v.volume = 70;
  v.audio_flags = 0x00010001u;
  v.display_resolution = 8;
  v.widescreen = 1;
  return v;
}

/* Reads a setting between two guards and returns its size; the bytes after
 * it must be untouched. */
static uint8_t out[8 + XE_XCONFIG_SETTING_MAX + 8];
static unsigned read_setting(const struct xe_xconfig_values *v,
    unsigned category, unsigned setting) {
  unsigned size, i;
  memset(out, 0xA5, sizeof(out));
  size = xe_xconfig_read(v, category, setting, out + 8);
  CHECK(size <= XE_XCONFIG_SETTING_MAX);
  for (i = 0; i < 8; ++i) CHECK(out[i] == 0xA5);
  for (i = 8 + size; i < sizeof(out); ++i) CHECK(out[i] == 0xA5);
  return size;
}

static int reads32(const struct xe_xconfig_values *v, unsigned category,
    unsigned setting, uint32_t expected) {
  return read_setting(v, category, setting) == 4 &&
         xe_xconfig_get32(out + 8) == expected;
}

static unsigned write32(struct xe_xconfig_values *v, unsigned category,
    unsigned setting, uint32_t value) {
  uint8_t in[4];
  xe_xconfig_put32(in, value);
  return xe_xconfig_write(v, category, setting, in, 4);
}

static void test_read(void) {
  struct xe_xconfig_values v = defaults();
  unsigned category, setting, i;

  CHECK(reads32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00400100u));
  v.video_standard = 2;
  CHECK(reads32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00400200u));
  v.video_standard = 3;
  CHECK(reads32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00400400u));
  v.pal_50 = 1;
  CHECK(reads32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00800300u));
  v.video_standard = 9;
  CHECK(reads32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION, 0));

  v = defaults();
  for (i = 1; i <= 7; ++i) CHECK(reads32(&v, XE_XCONFIG_USER, i, 0));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, 1));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_VIDEO_FLAGS,
      0x00010000u));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_AUDIO_FLAGS,
      0x00010001u));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_RETAIL_FLAGS, 0x40));
  v.kinect = 1;
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_RETAIL_FLAGS,
      0x20000040u));
  v.widescreen = 0;
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_VIDEO_FLAGS, 0));

  /* The country and the parental control flags are one byte each. */
  CHECK(read_setting(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_COUNTRY) == 1 &&
        out[8] == 103);
  CHECK(read_setting(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_FLAGS) == 1 &&
        out[8] == 3);

  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_AV_COMPONENT_SCREENSZ,
      0x050002D0u));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_AV_VGA_SCREENSZ,
      0x050002D0u));
  v.display_resolution = 13;
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_AV_COMPONENT_SCREENSZ,
      0));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_AV_VGA_SCREENSZ,
      0x05A00384u));
  v.display_resolution = 0xFFFFFFFFu;
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_AV_VGA_SCREENSZ, 0));
  CHECK(xe_xconfig_component_size(0) == 0x028001E0u);
  CHECK(xe_xconfig_component_size(16) == 0x07800438u);
  CHECK(xe_xconfig_vga_size(5) == 0x035001E0u);
  CHECK(xe_xconfig_vga_size(6) == 0x04000300u);
  CHECK(xe_xconfig_vga_size(9) == 0x05000300u);
  CHECK(xe_xconfig_vga_size(11) == 0x05000400u);
  CHECK(xe_xconfig_vga_size(12) == 0x05500300u);
  CHECK(xe_xconfig_vga_size(14) == 0x0690041Au);
  CHECK(xe_xconfig_vga_size(16) == 0x07800438u);
  CHECK(xe_xconfig_vga_size(7) == 0 && xe_xconfig_vga_size(17) == 0);

  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_GAME, 0xFF));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_PASSWORD, 0));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_MOVIE, 0xFF));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_GAME_RATING, 0));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_MOVIE_RATING, 0));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_ARCADE_FLAGS, 0));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_VERSION, 1));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_TV, 0xFF));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_TV_RATING, 0));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_EXPLICIT_VIDEO,
      0xFF));
  CHECK(reads32(&v, XE_XCONFIG_USER,
      XE_XCONFIG_USER_PC_EXPLICIT_VIDEO_RATING, 0));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_UNRATED_VIDEO, 0xFF));
  CHECK(reads32(&v, XE_XCONFIG_USER,
      XE_XCONFIG_USER_PC_UNRATED_VIDEO_RATING, 0));
  CHECK(reads32(&v, XE_XCONFIG_USER,
      XE_XCONFIG_USER_VIDEO_OUTPUT_BLACK_LEVELS, 0x300));

  CHECK(read_setting(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_HINT) == 0x40);
  for (i = 0; i < 0x40; ++i) CHECK(out[8 + i] == 0);
  CHECK(read_setting(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_PC_HINT_ANSWER) ==
        0x20);
  for (i = 0; i < 0x20; ++i) CHECK(out[8 + i] == 0);

  /* 0.7f and 1.0f as IEEE single. */
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3F333333u));
  v.volume = 100;
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3F800000u));
  v.volume = 0;
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME, 0));

  CHECK(read_setting(&v, XE_XCONFIG_CONSOLE,
      XE_XCONFIG_CONSOLE_SCREEN_SAVER) == 2 &&
        out[8] == 0x10 && out[9] == 0x00);
  CHECK(read_setting(&v, XE_XCONFIG_CONSOLE,
      XE_XCONFIG_CONSOLE_AUTO_SHUT_OFF) == 2 && !out[8] && !out[9]);
  CHECK(read_setting(&v, XE_XCONFIG_CONSOLE,
      XE_XCONFIG_CONSOLE_KEYBOARD_LAYOUT) == 2 && !out[8] && !out[9]);
  CHECK(reads32(&v, XE_XCONFIG_CONSOLE, XE_XCONFIG_CONSOLE_CAMERA_SETTINGS,
      1));

  /* Every category and setting a title can name: none writes past the
   * longest setting, and exactly the ones above exist. */
  i = 0;
  for (category = 0; category < 0x10; ++category)
    for (setting = 0; setting < 0x100; ++setting)
      if (read_setting(&v, category, setting)) ++i;
  CHECK(i == 1 + 32 + 4);
  CHECK(!read_setting(&v, 0xFFFF, XE_XCONFIG_USER_LANGUAGE));
  CHECK(!read_setting(&v, XE_XCONFIG_USER, 0xFFFF));
  CHECK(!read_setting(&v, XE_XCONFIG_USER, 0x109));
}

static int same(const struct xe_xconfig_values *a,
    const struct xe_xconfig_values *b) {
  return a->language == b->language && a->country == b->country &&
         a->video_standard == b->video_standard && a->volume == b->volume &&
         a->audio_flags == b->audio_flags &&
         a->display_resolution == b->display_resolution &&
         a->pal_50 == b->pal_50 && a->widescreen == b->widescreen &&
         a->kinect == b->kinect;
}

static void test_write(void) {
  struct xe_xconfig_values v = defaults(), before;
  uint8_t in[4];
  unsigned category, setting;

  /* A value that is already there changes nothing, so nothing is stored. */
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, 1) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, 4) ==
        XE_XCONFIG_CHANGED_LANGUAGE && v.language == 4);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, 4) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, 17) ==
        XE_XCONFIG_CHANGED_LANGUAGE && v.language == 17);
  /* Not a language. */
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, 0) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, 18) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE,
      0xFFFFFFFFu) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE,
      0x80000001u) == 0);
  CHECK(v.language == 17);

  /* The country is one byte, and one byte is enough to write it. */
  in[0] = 35;
  in[1] = in[2] = in[3] = 0xEE;
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_COUNTRY, in,
      1) == XE_XCONFIG_CHANGED_COUNTRY && v.country == 35);
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_COUNTRY, in,
      4) == 0 && v.country == 35);
  in[0] = 0xFF;
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_COUNTRY, in,
      1) == XE_XCONFIG_CHANGED_COUNTRY && v.country == 255);

  /* Fewer bytes than the setting has, none, or no buffer. */
  before = v;
  xe_xconfig_put32(in, 2);
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, in,
      3) == 0);
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, in,
      1) == 0);
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, in,
      0) == 0);
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_LANGUAGE, NULL,
      4) == 0);
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_COUNTRY, in,
      0) == 0);
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_COUNTRY, NULL,
      1) == 0);
  CHECK(xe_xconfig_write(&v, XE_XCONFIG_SECURED,
      XE_XCONFIG_SECURED_AV_REGION, in, 2) == 0);
  CHECK(same(&v, &before));

  /* The region: the standard and the 50 Hz flag are told apart. */
  v = defaults();
  CHECK(write32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00400100u) == 0);
  CHECK(write32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00400200u) == XE_XCONFIG_CHANGED_VIDEO_STANDARD &&
        v.video_standard == 2 && !v.pal_50);
  CHECK(write32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00800300u) == (XE_XCONFIG_CHANGED_VIDEO_STANDARD |
                       XE_XCONFIG_CHANGED_PAL_50) &&
        v.video_standard == 3 && v.pal_50);
  CHECK(write32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00400400u) == XE_XCONFIG_CHANGED_PAL_50 &&
        v.video_standard == 3 && !v.pal_50);
  CHECK(write32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x00400100u) == XE_XCONFIG_CHANGED_VIDEO_STANDARD &&
        v.video_standard == 1);
  CHECK(write32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION,
      0x12345678u) == 0 && v.video_standard == 1);
  CHECK(write32(&v, XE_XCONFIG_SECURED, XE_XCONFIG_SECURED_AV_REGION, 0) ==
        0 && v.video_standard == 1);

  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_VIDEO_FLAGS, 0) ==
        XE_XCONFIG_CHANGED_WIDESCREEN && !v.widescreen);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_VIDEO_FLAGS,
      0x0000FFFFu) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_VIDEO_FLAGS,
      0xFFFFFFFFu) == XE_XCONFIG_CHANGED_WIDESCREEN && v.widescreen == 1);

  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_AUDIO_FLAGS,
      0x00010001u) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_AUDIO_FLAGS,
      0x80030002u) == XE_XCONFIG_CHANGED_AUDIO &&
        v.audio_flags == 0x80030002u);

  /* Of the retail flags only the Kinect one is kept. */
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_RETAIL_FLAGS,
      0x000000C0u) == 0 && !v.kinect);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_RETAIL_FLAGS,
      0x20000040u) == XE_XCONFIG_CHANGED_KINECT && v.kinect == 1);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_RETAIL_FLAGS,
      0x20000000u) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_RETAIL_FLAGS, 0x40) ==
        XE_XCONFIG_CHANGED_KINECT && !v.kinect);

  /* The volume, a float from 0 to 1: 0.25, 0.7 again, then out of range
   * either way, the infinities, and two that are not numbers. */
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3E800000u) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 25);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3F333333u) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 70);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3F333333u) == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x40A00000u) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 100);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x7F800000u) == 0 && v.volume == 100);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x7F7FFFFFu) == 0 && v.volume == 100);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0xBF800000u) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0xFF800000u) == 0 && v.volume == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3F000000u) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 50);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x7FC00000u) == 0 && v.volume == 50);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0xFFFFFFFFu) == 0 && v.volume == 50);
  /* 0.004 rounds to 0 and 0.996 to 100. */
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3B83126Fu) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 0);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3F7EF9DBu) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 100);

  /* A half goes up, as it did: 0.005 is 1 and 0.045 is 5. */
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3BA3D70Au) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 1);
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3D3851EBu) == XE_XCONFIG_CHANGED_VOLUME && v.volume == 5);

  /* What is read back is what was written. */
  CHECK(write32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3E800000u));
  CHECK(reads32(&v, XE_XCONFIG_USER, XE_XCONFIG_USER_MUSIC_VOLUME,
      0x3E800000u));

  /* Every other setting, in every category, takes no write. */
  v = defaults();
  before = v;
  xe_xconfig_put32(in, 0x20000002u);
  for (category = 0; category < 0x10; ++category) {
    for (setting = 0; setting < 0x100; ++setting) {
      unsigned changed = xe_xconfig_write(&v, category, setting, in, 4);
      if (category == XE_XCONFIG_USER &&
          (setting == XE_XCONFIG_USER_COUNTRY ||
           setting == XE_XCONFIG_USER_VIDEO_FLAGS ||
           setting == XE_XCONFIG_USER_AUDIO_FLAGS ||
           setting == XE_XCONFIG_USER_RETAIL_FLAGS ||
           setting == XE_XCONFIG_USER_MUSIC_VOLUME)) {
        CHECK(changed != 0);
        v = before;
      } else {
        CHECK(changed == 0);
        CHECK(same(&v, &before));
      }
    }
  }
}

int main(void) {
  test_read();
  test_write();
  if (failures) {
    printf("core_xconfig_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_xconfig_test: ok\n");
  return 0;
}
