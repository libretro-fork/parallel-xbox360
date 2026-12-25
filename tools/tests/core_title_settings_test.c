#include "libretro/core_title_settings.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(x)                                     \
  do {                                               \
    if (!(x)) {                                      \
      printf("%s:%d: %s\n", __FILE__, __LINE__, #x); \
      return 1;                                      \
    }                                                \
  } while (0)

static char out[1024];

/* Exactly allocated, so a read past the text is seen. */
static size_t set(const char *text, const char *key, uint32_t value,
                  bool is_bool) {
  const size_t size = strlen(text);
  char *in = (char *)malloc(size ? size : 1);
  char *to = (char *)malloc(xe_title_settings_bound(size));
  size_t length;
  memcpy(in, text, size);
  length = xe_title_settings_set(in, size, key, value, is_bool, to);
  memcpy(out, to, length);
  out[length] = 0;
  free(in);
  free(to);
  return length;
}

static bool get(const char *text, const char *key, uint32_t *value) {
  const size_t size = strlen(text);
  char *in = (char *)malloc(size ? size : 1);
  bool found;
  memcpy(in, text, size);
  found = xe_title_settings_get(in, size, key, value);
  free(in);
  return found;
}

/* As toml++ wrote it for older versions of the core. */
static const char old_file[] =
    "# Game-specific config overrides\n# Title ID: 12345678\n\n"
    "[Console]\naudio_flag = 65537\nwidescreen = false\n\n"
    "[GPU]\naudio_flag = 3\nreadback_resolve = true\n";

int main(void) {
  static const char *const broken[] = {"",
                                       "\n",
                                       "[",
                                       "[Console",
                                       "[Console]",
                                       "[Console]\n",
                                       "[Console]\nflag",
                                       "[Console]\nflag =",
                                       "[Console]\nflag = \n",
                                       "[Console]\nflag = x",
                                       "[Console]\nflag = 4294967296",
                                       "[Console]\nflag = 1x",
                                       "[Console]\nflags = 1",
                                       "[Console]\nmy flag = 1",
                                       "flag = 1",
                                       "[GPU]\nflag = 1\n",
                                       "[Console]\nflag = = 1",
                                       "[Console]\nflag = -1",
                                       "[Console]\nflag = tru",
                                       "[Console]\nflag = \"1\"",
                                       "[Console]\n[GPU]\nflag = 1"};
  uint32_t value = 7;
  unsigned i;
  for (i = 0; i < sizeof(broken) / sizeof(broken[0]); ++i) {
    CHECK(!get(broken[i], "flag", &value) && value == 7);
    /* Each can be written to, and is then read. */
    CHECK(set(broken[i], "flag", 12, false));
    CHECK(get(out, "flag", &value) && value == 12);
    value = 7;
  }
  CHECK(get("[Console]\nflag = 4294967295", "flag", &value) &&
        value == UINT32_MAX);
  CHECK(get(" [Console]\r\n\tflag=true # yes\r\n", "flag", &value) &&
        value == 1);
  CHECK(get("[Console]\nflag = false", "flag", &value) && !value);
  CHECK(get(old_file, "audio_flag", &value) && value == 65537);

  set(old_file, "audio_flag", 0, false);
  CHECK(!strcmp(out,
                "# Game-specific config overrides\n# Title ID: 12345678\n\n"
                "[Console]\naudio_flag = 0\nwidescreen = false\n\n"
                "[GPU]\naudio_flag = 3\nreadback_resolve = true\n"));
  set(old_file, "kinect", 1, true);
  CHECK(!strcmp(
      out,
      "# Game-specific config overrides\n# Title ID: 12345678\n\n"
      "[Console]\naudio_flag = 65537\nwidescreen = false\nkinect = true\n\n"
      "[GPU]\naudio_flag = 3\nreadback_resolve = true\n"));
  set("", "audio_flag", UINT32_MAX, false);
  CHECK(!strcmp(out, "[Console]\naudio_flag = 4294967295\n"));
  set("[GPU]\nx = 1", "kinect", 0, true);
  CHECK(!strcmp(out, "[GPU]\nx = 1\n[Console]\nkinect = false\n"));
  CHECK(!set("", "a_key_that_is_far_too_long_for_a_line_of_its_own_here", 1,
             false));
  puts("title settings: ok");
  return 0;
}
