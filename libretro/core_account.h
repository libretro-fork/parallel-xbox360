#ifndef XE_CORE_ACCOUNT_H
#define XE_CORE_ACCOUNT_H
/* A profile's Account file: a 16-byte HMAC-SHA1, then 8 bytes of filler and
 * the account record, RC4-encrypted under a key made from that HMAC. The
 * file is on a drive, so its size is checked before a byte of it is read. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_inline.h>

#include "core_crypto.h"

#define XE_ACCOUNT_KEY_BYTES 16u
#define XE_ACCOUNT_INFO_BYTES 0x17Cu
#define XE_ACCOUNT_HEAD_BYTES 16u
#define XE_ACCOUNT_FILLER_BYTES 8u
#define XE_ACCOUNT_BODY_BYTES (XE_ACCOUNT_FILLER_BYTES + XE_ACCOUNT_INFO_BYTES)
#define XE_ACCOUNT_FILE_BYTES (XE_ACCOUNT_HEAD_BYTES + XE_ACCOUNT_BODY_BYTES)
#define XE_ACCOUNT_GAMERTAG_CHARS 16u

/* Reads the record out of a file of size bytes. 0 when the file is shorter
 * than an account file or was not made with this key; info is then as it
 * was. Bytes past the account file are not looked at. */
static INLINE int xe_account_decrypt(const uint8_t *key, const uint8_t *file,
                                     size_t size, uint8_t *info) {
  uint8_t rc4_key[20];
  uint8_t hash[20];
  uint8_t body[XE_ACCOUNT_BODY_BYTES];
  if (!key || !file || !info || size < XE_ACCOUNT_FILE_BYTES) {
    return 0;
  }
  if (!xe_hmac_sha1_3(key, XE_ACCOUNT_KEY_BYTES, file, XE_ACCOUNT_HEAD_BYTES,
                      NULL, 0, NULL, 0, rc4_key, sizeof(rc4_key))) {
    return 0;
  }
  if (!xe_rc4_16(rc4_key, XE_ACCOUNT_KEY_BYTES, file + XE_ACCOUNT_HEAD_BYTES,
                 sizeof(body), body, sizeof(body))) {
    return 0;
  }
  if (!xe_hmac_sha1_3(key, XE_ACCOUNT_KEY_BYTES, body, sizeof(body), NULL, 0,
                      NULL, 0, hash, sizeof(hash))) {
    return 0;
  }
  if (memcmp(file, hash, XE_ACCOUNT_HEAD_BYTES) != 0) {
    return 0;
  }
  memcpy(info, body + XE_ACCOUNT_FILLER_BYTES, XE_ACCOUNT_INFO_BYTES);
  return 1;
}

/* Writes the XE_ACCOUNT_FILE_BYTES of a file for the record. 0 when the
 * primitives refuse; file is then not an account file. */
static INLINE int xe_account_encrypt(const uint8_t *key, const uint8_t *info,
                                     uint8_t *file) {
  uint8_t rc4_key[20];
  uint8_t hash[20];
  uint8_t *body;
  if (!key || !info || !file) {
    return 0;
  }
  body = file + XE_ACCOUNT_HEAD_BYTES;
  memset(body, 0xFD, XE_ACCOUNT_FILLER_BYTES);
  memcpy(body + XE_ACCOUNT_FILLER_BYTES, info, XE_ACCOUNT_INFO_BYTES);
  if (!xe_hmac_sha1_3(key, XE_ACCOUNT_KEY_BYTES, body, XE_ACCOUNT_BODY_BYTES,
                      NULL, 0, NULL, 0, hash, sizeof(hash))) {
    return 0;
  }
  memcpy(file, hash, XE_ACCOUNT_HEAD_BYTES);
  if (!xe_hmac_sha1_3(key, XE_ACCOUNT_KEY_BYTES, file, XE_ACCOUNT_HEAD_BYTES,
                      NULL, 0, NULL, 0, rc4_key, sizeof(rc4_key))) {
    return 0;
  }
  return xe_rc4_16(rc4_key, XE_ACCOUNT_KEY_BYTES, body, XE_ACCOUNT_BODY_BYTES,
                   body, XE_ACCOUNT_BODY_BYTES);
}

/* Characters before the terminator of a 16-bit string in a field of max
 * characters; max when the field has none. Either byte order. */
static INLINE size_t xe_account_text16_length(const uint8_t *field,
                                              size_t max) {
  size_t i;
  for (i = 0; i < max; ++i) {
    if (!field[i * 2] && !field[i * 2 + 1]) {
      break;
    }
  }
  return i;
}

/* The same for a field of bytes. */
static INLINE size_t xe_account_text_length(const char *field, size_t max) {
  size_t i;
  for (i = 0; i < max; ++i) {
    if (!field[i]) {
      break;
    }
  }
  return i;
}

#endif
