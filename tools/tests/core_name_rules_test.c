/* libretro/core_name_rules.h: the names and patch file lines the core
 * recognizes without a regular expression. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_name_rules.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

#define S(text) text, sizeof(text) - 1

/* The line with its value switched, or "" if it has none to switch. */
static const char *switched(const char *line, const char *value) {
  static char out[128];
  size_t length, at = xe_rule_patch_enabled_value(line, strlen(line), &length);
  out[0] = 0;
  if (!at) return out;
  memcpy(out, line, at);
  strcpy(out + at, value);
  strcat(out, line + at + length);
  return out;
}

int main(void) {
  /* Directory names that are numbers. */
  CHECK(xe_rule_hex_name(S("E0000123456789AB"), 16, 0));
  CHECK(!xe_rule_hex_name(S("e0000123456789ab"), 16, 0));
  CHECK(!xe_rule_hex_name(S("E0000123456789A"), 16, 0));
  CHECK(!xe_rule_hex_name(S("E0000123456789ABC"), 16, 0));
  CHECK(!xe_rule_hex_name(S("E0000123456789AG"), 16, 0));
  CHECK(xe_rule_hex_name(S("4d5307E6"), 8, 1));
  CHECK(!xe_rule_hex_name(S("4d5307E6"), 8, 0));
  CHECK(!xe_rule_hex_name(S("4d5307 6"), 8, 1));
  CHECK(!xe_rule_hex_name(S(""), 8, 1));

  /* Gamertags. */
  CHECK(xe_rule_gamertag(S("A")));
  CHECK(xe_rule_gamertag(S("Major Nelson 42")));
  CHECK(xe_rule_gamertag(S("abcdefghijklmno")));
  CHECK(!xe_rule_gamertag(S("abcdefghijklmnop")));
  CHECK(!xe_rule_gamertag(S("")));
  CHECK(!xe_rule_gamertag(S("4chan")));
  CHECK(!xe_rule_gamertag(S(" Lead")));
  CHECK(!xe_rule_gamertag(S("Trail ")));
  CHECK(!xe_rule_gamertag(S("Two  Spaces")));
  CHECK(!xe_rule_gamertag(S("Under_score")));
  CHECK(!xe_rule_gamertag(S("Caf\xC3\xA9")));

  /* Patch file names. */
  CHECK(xe_rule_patch_file_name(S("4D5307E6 - Halo 3.patch.toml")));
  CHECK(xe_rule_patch_file_name(S("4d5307e6.patch.toml")));
  CHECK(!xe_rule_patch_file_name(S("4D5307E.patch.toml")));
  CHECK(!xe_rule_patch_file_name(S("4D5307EG - x.patch.toml")));
  CHECK(!xe_rule_patch_file_name(S("4D5307E6 - Halo 3.patch.toml.bak")));
  CHECK(!xe_rule_patch_file_name(S("4D5307E6 - Halo 3.toml")));
  CHECK(!xe_rule_patch_file_name(S(".patch.toml")));

  /* Lines. */
  CHECK(xe_rule_patch_line(S("[[patch]]")) == XE_PATCH_LINE_PATCH);
  CHECK(xe_rule_patch_line(S("  [[patch]] \r")) == XE_PATCH_LINE_PATCH);
  CHECK(xe_rule_patch_line(S("[[patch]] x")) == XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("[[other]]")) == XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("[section]")) == XE_PATCH_LINE_SECTION);
  CHECK(xe_rule_patch_line(S("\t[a.b]\r")) == XE_PATCH_LINE_SECTION);
  CHECK(xe_rule_patch_line(S("[]")) == XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("[a]b]")) == XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("# is_enabled = true")) == XE_PATCH_LINE_COMMENT);
  CHECK(xe_rule_patch_line(S("   #")) == XE_PATCH_LINE_COMMENT);
  CHECK(xe_rule_patch_line(S("is_enabled = true")) ==
        XE_PATCH_LINE_IS_ENABLED);
  CHECK(xe_rule_patch_line(S("    is_enabled=false # off\r")) ==
        XE_PATCH_LINE_IS_ENABLED);
  CHECK(xe_rule_patch_line(S("is_enabled = maybe")) ==
        XE_PATCH_LINE_IS_ENABLED);
  CHECK(xe_rule_patch_line(S("is_enabled =")) == XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("is_enabled =\r")) == XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("is_enabled")) == XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("is_enable = true")) == XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("name = \"is_enabled = true\"")) ==
        XE_PATCH_LINE_OTHER);
  CHECK(xe_rule_patch_line(S("")) == XE_PATCH_LINE_OTHER);

  /* Only the value changes. */
  CHECK(!strcmp(switched("is_enabled = true", "false"), "is_enabled = false"));
  CHECK(!strcmp(switched("    is_enabled=false # off\r", "true"),
                "    is_enabled=true # off\r"));
  CHECK(!strcmp(switched("is_enabled = maybe", "true"), ""));
  CHECK(!strcmp(switched("is_enabled = true\nmore", "false"), ""));
  CHECK(!strcmp(switched("enabled = true", "false"), ""));

  if (failures) return 1;
  printf("PASS: hex names, gamertags, patch file names and patch lines\n");
  return 0;
}
