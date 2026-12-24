#ifndef XENIA_LIBRETRO_CORE_USER_DATA_H_
#define XENIA_LIBRETRO_CORE_USER_DATA_H_

#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

/* Profile settings, properties and contexts are named by a 32-bit key that
 * says what the value is: a number in the low 16 bits, the value's size in
 * the next 12 and its type in the top four. The keys, the counts and the
 * sizes that come with them in a call are the title's. */

#define XE_USER_DATA_CONTEXT 0
#define XE_USER_DATA_INT32 1
#define XE_USER_DATA_INT64 2
#define XE_USER_DATA_DOUBLE 3
#define XE_USER_DATA_WSTRING 4
#define XE_USER_DATA_FLOAT 5
#define XE_USER_DATA_BINARY 6
#define XE_USER_DATA_DATETIME 7

/* The most bytes a string or binary value holds. */
#define XE_USER_DATA_MAX 0x3E8u

/* What a read of profile settings gives back: a header, then one record
 * for each setting, then the strings and binaries the records point at. */
#define XE_PROFILE_READ_HEADER_BYTES 8u
#define XE_PROFILE_SETTING_BYTES 40u
#define XE_PROFILE_SETTINGS_MAX 32u

static INLINE uint32_t xe_user_data_id(uint32_t key) { return key & 0xFFFFu; }

static INLINE uint32_t xe_user_data_size(uint32_t key) {
  return (key >> 16) & 0xFFFu;
}

static INLINE unsigned xe_user_data_type(uint32_t key) {
  return (unsigned)(key >> 28);
}

/* Whether a value of this type lives in a buffer of its own, with the
 * record holding its size and address. */
static INLINE int xe_user_data_type_has_buffer(unsigned type) {
  return type == XE_USER_DATA_WSTRING || type == XE_USER_DATA_BINARY;
}

/* Whether a value of this type is a 32-bit or a 64-bit integer. A profile
 * file can hold a value of any type under any key, so the type that counts
 * is the value's, not the one its key names. */
static INLINE int xe_user_data_type_is_s32(unsigned type) {
  return type == XE_USER_DATA_INT32 || type == XE_USER_DATA_CONTEXT;
}

static INLINE int xe_user_data_type_is_s64(unsigned type) {
  return type == XE_USER_DATA_INT64 || type == XE_USER_DATA_DATETIME;
}

/* The bytes kept for a key's string or binary: the size in the key, held
 * to XE_USER_DATA_MAX. */
static INLINE uint32_t xe_user_data_max_size(uint32_t key) {
  uint32_t size = xe_user_data_size(key);
  return size < XE_USER_DATA_MAX ? size : XE_USER_DATA_MAX;
}

/* How many bytes to take of a value a title gives with @provided bytes.
 * A number is four or eight bytes, by its type unless the title says one
 * of the two. A string or binary is what the title gives, up to what its
 * key allows; a title that gives no size gets XE_USER_DATA_MAX. */
static INLINE uint32_t xe_user_data_valid_size(uint32_t key,
    uint32_t provided) {
  unsigned type = xe_user_data_type(key);
  if (!xe_user_data_type_has_buffer(type)) {
    if (provided == 4 || provided == 8) return provided;
    if (type == XE_USER_DATA_CONTEXT || type == XE_USER_DATA_FLOAT ||
        type == XE_USER_DATA_INT32)
      return 4;
    return 8;
  }
  if (!provided) return XE_USER_DATA_MAX;
  return provided < xe_user_data_max_size(key) ? provided
                                               : xe_user_data_max_size(key);
}

/* The buffer a read of @count settings needs, for the big-endian keys at
 * @keys, stored in *@out_bytes. A read for other users, by XUID, asks for
 * that much for each of @xuid_count of them and never for less than one.
 * Returns 0, with nothing stored, for no settings, more than
 * XE_PROFILE_SETTINGS_MAX, no keys, or a size that does not fit 32 bits. */
static INLINE int xe_profile_read_size(const uint8_t *keys, uint32_t count,
    int by_xuid, uint32_t xuid_count, uint32_t *out_bytes) {
  uint32_t bytes = 0, i;
  if (!keys || !count || count > XE_PROFILE_SETTINGS_MAX) return 0;
  for (i = 0; i < count; ++i) {
    const uint8_t *p = keys + (size_t)i * 4;
    uint32_t key = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                   ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    bytes += XE_PROFILE_SETTING_BYTES;
    if (xe_user_data_type_has_buffer(xe_user_data_type(key)))
      bytes += xe_user_data_size(key);
  }
  if (by_xuid) {
    if (!xuid_count) xuid_count = 1;
    if (bytes > (0xFFFFFFFFu - XE_PROFILE_READ_HEADER_BYTES) / xuid_count)
      return 0;
    bytes *= xuid_count;
  }
  *out_bytes = bytes + XE_PROFILE_READ_HEADER_BYTES;
  return 1;
}

/* How many of the @count records of @bytes each, in an array at guest
 * address @address, lie inside the guest's 4 GiB: @count, or fewer when the
 * array would run off the end. None for a null address. */
static INLINE uint32_t xe_guest_array_count(uint32_t address, uint32_t count,
    uint32_t bytes) {
  uint32_t room;
  if (!address || !bytes) return 0;
  /* 2^32 - address, which fits since address is not zero. */
  room = (0xFFFFFFFFu - address) + 1u;
  return count < room / bytes ? count : room / bytes;
}

#endif /* XENIA_LIBRETRO_CORE_USER_DATA_H_ */
