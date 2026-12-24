/* libretro/core_user_data.h: the keys of profile settings and properties,
 * the sizes taken from a title for them, and arrays of records at a guest
 * address with a count that runs off the address space. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_user_data.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

#define KEY(type, size, id) \
  (((uint32_t)(type) << 28) | ((uint32_t)(size) << 16) | (uint32_t)(id))

static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static void test_keys(void) {
  /* XPROFILE_GAMER_YAXIS_INVERSION and a title-specific binary. */
  CHECK(xe_user_data_type(0x10040002u) == XE_USER_DATA_INT32);
  CHECK(xe_user_data_size(0x10040002u) == 4);
  CHECK(xe_user_data_id(0x10040002u) == 2);
  CHECK(xe_user_data_type(0x63E83FFFu) == XE_USER_DATA_BINARY);
  CHECK(xe_user_data_size(0x63E83FFFu) == 0x3E8);
  CHECK(xe_user_data_id(0x63E83FFFu) == 0x3FFF);
  CHECK(xe_user_data_type(0xFFFFFFFFu) == 15);
  CHECK(xe_user_data_size(0xFFFFFFFFu) == 0xFFF);
  CHECK(xe_user_data_id(0xFFFFFFFFu) == 0xFFFF);

  {
    /* Integers by the value's own type, every one of the 256 a file can
     * give. */
    unsigned type;
    for (type = 0; type < 256; ++type) {
      CHECK(xe_user_data_type_is_s32(type) ==
            (type == XE_USER_DATA_INT32 || type == XE_USER_DATA_CONTEXT));
      CHECK(xe_user_data_type_is_s64(type) ==
            (type == XE_USER_DATA_INT64 || type == XE_USER_DATA_DATETIME));
      CHECK(!(xe_user_data_type_is_s32(type) &&
              xe_user_data_type_is_s64(type)));
    }
  }
  CHECK(xe_user_data_type_has_buffer(XE_USER_DATA_WSTRING));
  CHECK(xe_user_data_type_has_buffer(XE_USER_DATA_BINARY));
  CHECK(!xe_user_data_type_has_buffer(XE_USER_DATA_CONTEXT));
  CHECK(!xe_user_data_type_has_buffer(XE_USER_DATA_INT32));
  CHECK(!xe_user_data_type_has_buffer(XE_USER_DATA_INT64));
  CHECK(!xe_user_data_type_has_buffer(XE_USER_DATA_DOUBLE));
  CHECK(!xe_user_data_type_has_buffer(XE_USER_DATA_FLOAT));
  CHECK(!xe_user_data_type_has_buffer(XE_USER_DATA_DATETIME));
  CHECK(!xe_user_data_type_has_buffer(15));

  /* The key's size, held to 1000 bytes. */
  CHECK(xe_user_data_max_size(KEY(XE_USER_DATA_BINARY, 0, 1)) == 0);
  CHECK(xe_user_data_max_size(KEY(XE_USER_DATA_BINARY, 999, 1)) == 999);
  CHECK(xe_user_data_max_size(KEY(XE_USER_DATA_BINARY, 1000, 1)) == 1000);
  CHECK(xe_user_data_max_size(KEY(XE_USER_DATA_BINARY, 1001, 1)) == 1000);
  CHECK(xe_user_data_max_size(KEY(XE_USER_DATA_WSTRING, 0xFFF, 1)) == 1000);
}

static void test_valid_size(void) {
  uint32_t key;
  /* Numbers: four or eight by type, or whichever of the two is given. */
  key = KEY(XE_USER_DATA_INT32, 4, 1);
  CHECK(xe_user_data_valid_size(key, 0) == 4);
  CHECK(xe_user_data_valid_size(key, 4) == 4);
  CHECK(xe_user_data_valid_size(key, 8) == 8);
  CHECK(xe_user_data_valid_size(key, 3) == 4);
  CHECK(xe_user_data_valid_size(key, 0xFFFFFFFFu) == 4);
  CHECK(xe_user_data_valid_size(KEY(XE_USER_DATA_CONTEXT, 0, 1), 100) == 4);
  CHECK(xe_user_data_valid_size(KEY(XE_USER_DATA_FLOAT, 4, 1), 1) == 4);
  CHECK(xe_user_data_valid_size(KEY(XE_USER_DATA_INT64, 8, 1), 0) == 8);
  CHECK(xe_user_data_valid_size(KEY(XE_USER_DATA_INT64, 8, 1), 4) == 4);
  CHECK(xe_user_data_valid_size(KEY(XE_USER_DATA_DOUBLE, 8, 1), 16) == 8);
  CHECK(xe_user_data_valid_size(KEY(XE_USER_DATA_DATETIME, 8, 1), 7) == 8);
  CHECK(xe_user_data_valid_size(KEY(15, 0, 1), 0xFFFFFFFFu) == 8);

  /* A string or a binary: what is given, within what the key allows. */
  key = KEY(XE_USER_DATA_BINARY, 64, 1);
  CHECK(xe_user_data_valid_size(key, 1) == 1);
  CHECK(xe_user_data_valid_size(key, 64) == 64);
  CHECK(xe_user_data_valid_size(key, 65) == 64);
  CHECK(xe_user_data_valid_size(key, 0xFFFFFFFFu) == 64);
  CHECK(xe_user_data_valid_size(key, 0) == 1000);
  key = KEY(XE_USER_DATA_WSTRING, 0xFFF, 1);
  CHECK(xe_user_data_valid_size(key, 999) == 999);
  CHECK(xe_user_data_valid_size(key, 0x1000) == 1000);
  CHECK(xe_user_data_valid_size(key, 0xFFFFFFFFu) == 1000);
  CHECK(xe_user_data_valid_size(KEY(XE_USER_DATA_BINARY, 0, 1), 8) == 0);
}

static void test_read_size(void) {
  static uint8_t keys[(XE_PROFILE_SETTINGS_MAX + 1) * 4];
  uint32_t bytes = 77, i;

  put32(keys, 0x10040002u);
  put32(keys + 4, KEY(XE_USER_DATA_WSTRING, 0x40, 0x40));
  put32(keys + 8, KEY(XE_USER_DATA_BINARY, 0x3E8, 0x3FFF));
  put32(keys + 12, KEY(XE_USER_DATA_INT64, 8, 9));

  /* A header and a record each; the string and the binary add their
   * sizes, the numbers nothing. */
  CHECK(xe_profile_read_size(keys, 1, 0, 0, &bytes) && bytes == 8 + 40);
  CHECK(xe_profile_read_size(keys, 2, 0, 0, &bytes) &&
        bytes == 8 + 80 + 0x40);
  CHECK(xe_profile_read_size(keys, 4, 0, 0, &bytes) &&
        bytes == 8 + 160 + 0x40 + 0x3E8);
  /* Without XUIDs their count is not looked at. */
  CHECK(xe_profile_read_size(keys, 4, 0, 0xFFFFFFFFu, &bytes) &&
        bytes == 8 + 160 + 0x40 + 0x3E8);

  /* By XUID: for each of them, and for one when the count says none, since
   * one is what gets written. */
  CHECK(xe_profile_read_size(keys, 4, 1, 1, &bytes) &&
        bytes == 8 + 160 + 0x40 + 0x3E8);
  CHECK(xe_profile_read_size(keys, 4, 1, 3, &bytes) &&
        bytes == 8 + 3 * (160 + 0x40 + 0x3E8));
  CHECK(xe_profile_read_size(keys, 4, 1, 0, &bytes) &&
        bytes == 8 + 160 + 0x40 + 0x3E8);

  /* A count of users that takes the size past 32 bits. 1224 bytes each:
   * 3508960 of them fit, with the header, and 3508961 do not. */
  CHECK(xe_profile_read_size(keys, 4, 1, 3508960u, &bytes) &&
        bytes == 8u + 3508960u * 1224u);
  bytes = 77;
  CHECK(!xe_profile_read_size(keys, 4, 1, 3508961u, &bytes) && bytes == 77);
  CHECK(!xe_profile_read_size(keys, 4, 1, 0x80000000u, &bytes));
  CHECK(!xe_profile_read_size(keys, 4, 1, 0xFFFFFFFFu, &bytes));
  CHECK(bytes == 77);

  /* No settings, too many, no keys. */
  CHECK(!xe_profile_read_size(keys, 0, 0, 0, &bytes));
  CHECK(!xe_profile_read_size(keys, XE_PROFILE_SETTINGS_MAX + 1, 0, 0,
      &bytes));
  CHECK(!xe_profile_read_size(keys, 0xFFFFFFFFu, 0, 0, &bytes));
  CHECK(!xe_profile_read_size(NULL, 1, 0, 0, &bytes));
  CHECK(bytes == 77);

  /* The most there can be: 32 settings of the largest size a key can say. */
  for (i = 0; i < XE_PROFILE_SETTINGS_MAX; ++i)
    put32(keys + i * 4, KEY(XE_USER_DATA_BINARY, 0xFFF, i));
  CHECK(xe_profile_read_size(keys, XE_PROFILE_SETTINGS_MAX, 0, 0, &bytes) &&
        bytes == 8 + 32 * (40 + 0xFFF));
}

static void test_array_count(void) {
  /* Records of 40 bytes. */
  CHECK(xe_guest_array_count(0x40000000u, 5, 40) == 5);
  CHECK(xe_guest_array_count(0x40000000u, 0, 40) == 0);
  CHECK(xe_guest_array_count(0, 5, 40) == 0);
  CHECK(xe_guest_array_count(0x40000000u, 5, 0) == 0);
  /* 400 bytes left: ten fit, and of eleven or four billion, ten. */
  CHECK(xe_guest_array_count(0xFFFFFE70u, 10, 40) == 10);
  CHECK(xe_guest_array_count(0xFFFFFE70u, 11, 40) == 10);
  CHECK(xe_guest_array_count(0xFFFFFE70u, 0xFFFFFFFFu, 40) == 10);
  /* 39 bytes left, one byte left. */
  CHECK(xe_guest_array_count(0xFFFFFFD9u, 1, 40) == 0);
  CHECK(xe_guest_array_count(0xFFFFFFD8u, 1, 40) == 1);
  CHECK(xe_guest_array_count(0xFFFFFFFFu, 1, 40) == 0);
  CHECK(xe_guest_array_count(0xFFFFFFFFu, 9, 1) == 1);
  /* From the first address there is, everything but one byte. */
  CHECK(xe_guest_array_count(1, 0xFFFFFFFFu, 1) == 0xFFFFFFFFu);
  CHECK(xe_guest_array_count(1, 0xFFFFFFFFu, 8) == 0x1FFFFFFFu);
  CHECK(xe_guest_array_count(0x80000000u, 0xFFFFFFFFu, 8) == 0x10000000u);
  CHECK(xe_guest_array_count(0x80000000u, 3, 0xFFFFFFFFu) == 0);
}

int main(void) {
  test_keys();
  test_valid_size();
  test_read_size();
  test_array_count();
  if (failures) {
    printf("core_user_data_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_user_data_test: ok\n");
  return 0;
}
