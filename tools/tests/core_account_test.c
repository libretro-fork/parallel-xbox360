/* libretro/core_account.h: an account file's framing, with stand-ins for
 * the two primitives so that only the framing is under test: sizes, the
 * check of the first 16 bytes, and what is left alone on a refusal. The
 * real primitives are run by the JIT smoke test. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_account.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static int refuse_hmac;
static int refuse_rc4;

/* A keyed sum of the three inputs, spread over 20 bytes. */
int xe_hmac_sha1_3(const uint8_t *key, size_t key_size, const uint8_t *a,
                   size_t a_size, const uint8_t *b, size_t b_size,
                   const uint8_t *c, size_t c_size, uint8_t *out,
                   size_t out_size) {
  uint32_t state = 0x811C9DC5u;
  size_t i;
  (void)b;
  (void)c;
  if (refuse_hmac || b_size || c_size || out_size < 20) {
    return 0;
  }
  for (i = 0; i < key_size; ++i) {
    state = (state ^ key[i]) * 16777619u;
  }
  for (i = 0; i < a_size; ++i) {
    state = (state ^ a[i]) * 16777619u;
  }
  for (i = 0; i < 20; ++i) {
    state = state * 1103515245u + 12345u;
    out[i] = (uint8_t)(state >> 16);
  }
  return 1;
}

/* Its own inverse, in place or not. */
int xe_rc4_16(const uint8_t *key, size_t key_size, const uint8_t *input,
              size_t size, uint8_t *out, size_t out_size) {
  size_t i;
  if (refuse_rc4 || key_size != 16 || out_size < size) {
    return 0;
  }
  for (i = 0; i < size; ++i) {
    out[i] = (uint8_t)(input[i] ^ (uint8_t)(key[i % 16] + i * 7));
  }
  return 1;
}

static const uint8_t key_a[16] = {1, 2,  3,  4,  5,  6,  7,  8,
                                  9, 10, 11, 12, 13, 14, 15, 16};
static const uint8_t key_b[16] = {1, 2,  3,  4,  5,  6,  7,  8,
                                  9, 10, 11, 12, 13, 14, 15, 17};

int main(void) {
  uint8_t info[XE_ACCOUNT_INFO_BYTES];
  uint8_t back[XE_ACCOUNT_INFO_BYTES];
  uint8_t untouched[XE_ACCOUNT_INFO_BYTES];
  uint8_t file[XE_ACCOUNT_FILE_BYTES];
  uint8_t body[XE_ACCOUNT_BODY_BYTES];
  uint8_t rc4_key[20];
  size_t i, size;

  CHECK(XE_ACCOUNT_FILE_BYTES == 0x17C + 0x18);
  CHECK(XE_ACCOUNT_BODY_BYTES == 0x17C + 8);

  for (i = 0; i < sizeof(info); ++i) {
    info[i] = (uint8_t)(i * 3 + 1);
  }
  memset(untouched, 0xA5, sizeof(untouched));

  /* A file made and read back, and what is inside it: the filler, then the
   * record, under a key made from the first 16 bytes. */
  CHECK(xe_account_encrypt(key_a, info, file));
  memcpy(back, untouched, sizeof(back));
  CHECK(xe_account_decrypt(key_a, file, sizeof(file), back));
  CHECK(!memcmp(back, info, sizeof(info)));
  CHECK(xe_hmac_sha1_3(key_a, 16, file, 16, NULL, 0, NULL, 0, rc4_key, 20));
  CHECK(xe_rc4_16(rc4_key, 16, file + 16, sizeof(body), body, sizeof(body)));
  for (i = 0; i < 8; ++i) {
    CHECK(body[i] == 0xFD);
  }
  CHECK(!memcmp(body + 8, info, sizeof(info)));

  /* Another key: refused, and the caller's record is as it was. */
  memcpy(back, untouched, sizeof(back));
  CHECK(!xe_account_decrypt(key_b, file, sizeof(file), back));
  CHECK(!memcmp(back, untouched, sizeof(back)));

  /* Every shorter file, each in a block of exactly its size so that a read
   * past it is one the sanitizer sees. The old check let a file of the
   * record's size through and read 24 bytes past it. */
  for (size = 0; size < sizeof(file); ++size) {
    uint8_t *shorter = (uint8_t *)malloc(size ? size : 1);
    if (!shorter) {
      return 1;
    }
    memcpy(shorter, file, size);
    CHECK(!xe_account_decrypt(key_a, shorter, size, back));
    free(shorter);
  }
  CHECK(!memcmp(back, untouched, sizeof(back)));
  /* A longer one: what is past the account file is not looked at. */
  {
    uint8_t *longer = (uint8_t *)malloc(sizeof(file) + 100);
    if (!longer) {
      return 1;
    }
    memcpy(longer, file, sizeof(file));
    memset(longer + sizeof(file), 0x77, 100);
    CHECK(xe_account_decrypt(key_a, longer, sizeof(file) + 100, back));
    CHECK(!memcmp(back, info, sizeof(info)));
    free(longer);
  }

  /* Any byte of the file changed: refused. */
  for (i = 0; i < sizeof(file); ++i) {
    file[i] ^= 0x40;
    memcpy(back, untouched, sizeof(back));
    CHECK(!xe_account_decrypt(key_a, file, sizeof(file), back));
    CHECK(!memcmp(back, untouched, sizeof(back)));
    file[i] ^= 0x40;
  }
  CHECK(xe_account_decrypt(key_a, file, sizeof(file), back));

  /* A primitive that refuses, and arguments that are not there. */
  refuse_hmac = 1;
  memcpy(back, untouched, sizeof(back));
  CHECK(!xe_account_decrypt(key_a, file, sizeof(file), back));
  CHECK(!memcmp(back, untouched, sizeof(back)));
  {
    uint8_t other[XE_ACCOUNT_FILE_BYTES];
    CHECK(!xe_account_encrypt(key_a, info, other));
  }
  refuse_hmac = 0;
  refuse_rc4 = 1;
  CHECK(!xe_account_decrypt(key_a, file, sizeof(file), back));
  CHECK(!memcmp(back, untouched, sizeof(back)));
  {
    uint8_t other[XE_ACCOUNT_FILE_BYTES];
    CHECK(!xe_account_encrypt(key_a, info, other));
  }
  refuse_rc4 = 0;
  CHECK(!xe_account_decrypt(NULL, file, sizeof(file), back));
  CHECK(!xe_account_decrypt(key_a, NULL, sizeof(file), back));
  CHECK(!xe_account_decrypt(key_a, file, sizeof(file), NULL));
  CHECK(!xe_account_encrypt(NULL, info, file));
  CHECK(!xe_account_encrypt(key_a, NULL, file));
  CHECK(!xe_account_encrypt(key_a, info, NULL));

  /* Text in a field: up to its terminator, or all of a field without one. */
  {
    uint8_t tag[32];
    char domain[20];
    memset(tag, 0x41, sizeof(tag));
    CHECK(xe_account_text16_length(tag, 16) == 16);
    CHECK(xe_account_text16_length(tag, 0) == 0);
    tag[10] = 0; /* half a character */
    CHECK(xe_account_text16_length(tag, 16) == 16);
    tag[11] = 0;
    CHECK(xe_account_text16_length(tag, 16) == 5);
    tag[0] = 0;
    tag[1] = 0;
    CHECK(xe_account_text16_length(tag, 16) == 0);
    memset(domain, 'x', sizeof(domain));
    CHECK(xe_account_text_length(domain, sizeof(domain)) == 20);
    domain[19] = 0;
    CHECK(xe_account_text_length(domain, sizeof(domain)) == 19);
    domain[0] = 0;
    CHECK(xe_account_text_length(domain, sizeof(domain)) == 0);
    CHECK(xe_account_text_length(domain + 1, 0) == 0);
  }

  if (failures) {
    printf("core_account_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_account_test: ok\n");
  return 0;
}
