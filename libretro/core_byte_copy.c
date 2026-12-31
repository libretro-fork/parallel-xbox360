#include "core_byte_copy.h"

#include <stdint.h>
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64)
#define XE_COPY_X64 1
#include <immintrin.h>
#include <retro_atomic.h>
#ifdef _MSC_VER
#include <intrin.h>
#define XE_COPY_FOR(name)
#else
#define XE_COPY_FOR(name) __attribute__((target(name)))
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
#define XE_COPY_ARM64 1
#include <arm_neon.h>
#endif

#if defined(XE_COPY_X64) || defined(XE_COPY_ARM64)
/* Where each byte of 16 comes from. */
static const unsigned char order16[16] =
    {1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14};
static const unsigned char order32[16] =
    {3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12};
static const unsigned char order64[16] =
    {7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8};
#endif

#ifdef XE_COPY_X64

#define HAS_AVX2 2
#define HAS_MOVDIR64B 4

/* What the processor and the system have. Any thread finds the same. */
static int features(void) {
  static retro_atomic_int_t known;
  int found = retro_atomic_load_relaxed_int(&known);
  if (!found) {
    found = 1;
#ifdef _MSC_VER
    {
      int leaf[4];
      __cpuid(leaf, 0);
      if (leaf[0] >= 7) {
        __cpuid(leaf, 1);
        if ((leaf[2] & (1 << 27)) && (_xgetbv(0) & 6) == 6) {
          __cpuidex(leaf, 7, 0);
          if (leaf[1] & (1 << 5)) found |= HAS_AVX2;
        }
        __cpuidex(leaf, 7, 0);
        if (leaf[2] & (1 << 28)) found |= HAS_MOVDIR64B;
      }
    }
#else
    {
      unsigned a = 7, b, c = 0, d;
      if (__builtin_cpu_supports("avx2")) found |= HAS_AVX2;
      __asm__("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
      (void)b;
      if (c & (1u << 28)) found |= HAS_MOVDIR64B;
    }
#endif
    retro_atomic_store_relaxed_int(&known, found);
  }
  return found;
}

/* The whole blocks of |size| bytes, and how many bytes those are. */
#define SWAP(bits) \
XE_COPY_FOR("avx2") \
static size_t swap_wide##bits(unsigned char *to, const unsigned char *from, \
    size_t size) { \
  const __m256i turn = _mm256_broadcastsi128_si256( \
      _mm_loadu_si128((const __m128i *)order##bits)); \
  size_t at = 0; \
  for (; at + 64 <= size; at += 64) { \
    const __m256i a = _mm256_loadu_si256((const __m256i *)(from + at)); \
    const __m256i b = _mm256_loadu_si256((const __m256i *)(from + at + 32)); \
    _mm256_storeu_si256((__m256i *)(to + at), _mm256_shuffle_epi8(a, turn)); \
    _mm256_storeu_si256((__m256i *)(to + at + 32), \
        _mm256_shuffle_epi8(b, turn)); \
  } \
  if (at + 32 <= size) { \
    const __m256i a = _mm256_loadu_si256((const __m256i *)(from + at)); \
    _mm256_storeu_si256((__m256i *)(to + at), _mm256_shuffle_epi8(a, turn)); \
    at += 32; \
  } \
  if (at + 16 <= size) { \
    _mm_storeu_si128((__m128i *)(to + at), _mm_shuffle_epi8( \
        _mm_loadu_si128((const __m128i *)(from + at)), \
        _mm256_castsi256_si128(turn))); \
    at += 16; \
  } \
  return at; \
} \
XE_COPY_FOR("ssse3") \
static size_t swap_blocks##bits(unsigned char *to, const unsigned char *from, \
    size_t size) { \
  const __m128i turn = _mm_loadu_si128((const __m128i *)order##bits); \
  size_t at = 0; \
  if (size >= 64 && (features() & HAS_AVX2)) \
    return swap_wide##bits(to, from, size); \
  for (; at + 16 <= size; at += 16) \
    _mm_storeu_si128((__m128i *)(to + at), _mm_shuffle_epi8( \
        _mm_loadu_si128((const __m128i *)(from + at)), turn)); \
  return at; \
}

SWAP(16)
SWAP(32)
SWAP(64)

#elif defined(XE_COPY_ARM64)

/* The whole blocks of |size| bytes, and how many bytes those are. */
#define SWAP(bits) \
static size_t swap_blocks##bits(unsigned char *to, const unsigned char *from, \
    size_t size) { \
  const uint8x16_t turn = vld1q_u8(order##bits); \
  size_t at = 0; \
  for (; at + 16 <= size; at += 16) \
    vst1q_u8(to + at, vqtbl1q_u8(vld1q_u8(from + at), turn)); \
  return at; \
}

SWAP(16)
SWAP(32)
SWAP(64)

#else

#define swap_blocks16(to, from, size) 0
#define swap_blocks32(to, from, size) 0
#define swap_blocks64(to, from, size) 0

#endif

void xe_copy_swap16(void *to, const void *from, size_t count) {
  unsigned char *const out = (unsigned char *)to;
  const unsigned char *const in = (const unsigned char *)from;
  size_t at = swap_blocks16(out, in, count * 2);
  for (; at < count * 2; at += 2) {
    uint16_t value;
    memcpy(&value, in + at, 2);
    value = (uint16_t)(value >> 8 | value << 8);
    memcpy(out + at, &value, 2);
  }
}

static uint32_t turned(uint32_t value) {
  return value >> 24 | (value >> 8 & 0xFF00) | (value & 0xFF00) << 8 |
      value << 24;
}

void xe_copy_swap32(void *to, const void *from, size_t count) {
  unsigned char *const out = (unsigned char *)to;
  const unsigned char *const in = (const unsigned char *)from;
  size_t at = swap_blocks32(out, in, count * 4);
  for (; at < count * 4; at += 4) {
    uint32_t value;
    memcpy(&value, in + at, 4);
    value = turned(value);
    memcpy(out + at, &value, 4);
  }
}

void xe_copy_swap64(void *to, const void *from, size_t count) {
  unsigned char *const out = (unsigned char *)to;
  const unsigned char *const in = (const unsigned char *)from;
  size_t at = swap_blocks64(out, in, count * 8);
  for (; at < count * 8; at += 8) {
    uint64_t value;
    memcpy(&value, in + at, 8);
    value = (uint64_t)turned((uint32_t)value) << 32 |
        turned((uint32_t)(value >> 32));
    memcpy(out + at, &value, 8);
  }
}

#ifdef XE_COPY_X64

/* A line of 64 bytes to where one starts. */
XE_COPY_FOR("avx")
static void stream_line(unsigned char *to, const unsigned char *from) {
  const __m256 a = _mm256_loadu_ps((const float *)from);
  const __m256 b = _mm256_loadu_ps((const float *)(from + 32));
  _mm256_stream_ps((float *)to, a);
  _mm256_stream_ps((float *)(to + 32), b);
}

#ifdef _MSC_VER
#define move_line(to, from) _movdir64b(to, from)
#else
static void move_line(unsigned char *to, const unsigned char *from) {
  __asm__ __volatile__("movdir64b %1, %0"
      : : "r"(to), "m"(*(const char (*)[64])from) : "memory");
}
#endif

/* Four pages side by side, which is as many as the processor reads ahead in. */
#define STREAM(line) \
  for (; size - at >= 16384; at += 16384) { \
    for (i = 0; i < 4096; i += 64) { \
      line(to + at + i, from + at + i); \
      line(to + at + i + 4096, from + at + i + 4096); \
      line(to + at + i + 8192, from + at + i + 8192); \
      line(to + at + i + 12288, from + at + i + 12288); \
    } \
  } \
  for (; size - at >= 64; at += 64) line(to + at, from + at)

XE_COPY_FOR("avx")
static size_t stream_lines(unsigned char *to, const unsigned char *from,
    size_t size) {
  size_t at = 0, i;
  STREAM(stream_line);
  _mm256_zeroupper();
  return at;
}

static size_t move_lines(unsigned char *to, const unsigned char *from,
    size_t size) {
  size_t at = 0, i;
  STREAM(move_line);
  return at;
}

void xe_copy_streamed(void *to, const void *from, size_t size) {
  unsigned char *out = (unsigned char *)to;
  const unsigned char *in = (const unsigned char *)from;
  const size_t before = (size_t)(0 - (uintptr_t)to) & 63;
  if (size >= 256) {
    size_t done;
    memcpy(out, in, before);
    out += before;
    in += before;
    size -= before;
    done = features() & HAS_MOVDIR64B ? move_lines(out, in, size) :
        stream_lines(out, in, size);
    out += done;
    in += done;
    size -= done;
  }
  memcpy(out, in, size);
  _mm_sfence();
}

#else

void xe_copy_streamed(void *to, const void *from, size_t size) {
  memcpy(to, from, size);
}

#endif
