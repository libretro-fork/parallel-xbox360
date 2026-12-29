/* libretro/core_name_rules.h: the names the core recognizes
 * without a regular expression. */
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

  if (failures) return 1;
  printf("PASS: hex names, gamertags and patch file names\n");
  return 0;
}
