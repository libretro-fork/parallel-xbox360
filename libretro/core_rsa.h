#ifndef XENIA_LIBRETRO_CORE_RSA_H_
#define XENIA_LIBRETRO_CORE_RSA_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_inline.h>

/* The RSA public operation, base^exponent mod modulus, on numbers of a
 * fixed largest size held on the stack: no allocation, and a size from the
 * guest is either one of the sizes below or refused.
 *
 * Numbers are arrays of 32-bit digits, least significant first. */

/* 4096 bits, the largest key the console's own library takes. */
#define XE_RSA_MAX_QWORDS 64
#define XE_RSA_MIN_QWORDS 8
#define XE_RSA_MAX_DIGITS (XE_RSA_MAX_QWORDS * 2)

/* The number of digits of @a without its leading zeros. */
static INLINE unsigned xe_rsa_length(const uint32_t *a, unsigned count) {
  while (count && !a[count - 1]) --count;
  return count;
}

/* product = a * b, @count digits each, 2 * @count digits out. */
static INLINE void xe_rsa_multiply(uint32_t *product, const uint32_t *a,
    const uint32_t *b, unsigned count) {
  unsigned i, j;
  memset(product, 0, (size_t)count * 2 * sizeof(uint32_t));
  for (i = 0; i < count; ++i) {
    uint64_t carry = 0;
    if (!a[i]) continue;
    for (j = 0; j < count; ++j) {
      uint64_t t = (uint64_t)a[i] * b[j] + product[i + j] + carry;
      product[i + j] = (uint32_t)t;
      carry = t >> 32;
    }
    product[i + count] = (uint32_t)carry;
  }
}

/* Leaves a mod m in the low @m_count digits of @a and zero above them. @a
 * has @a_count digits and room for one more. @m_count is at least 1 and
 * m's top digit is not zero. Long division, a digit of quotient at a time
 * (Knuth's algorithm D), the quotient not kept. */
static INLINE void xe_rsa_reduce(uint32_t *a, unsigned a_count,
    const uint32_t *m, unsigned m_count) {
  uint32_t v[XE_RSA_MAX_DIGITS];
  unsigned shift = 0, i, j;
  uint32_t top = m[m_count - 1];
  uint64_t carry;
  if (a_count < m_count) return;
  if (m_count == 1) {
    uint64_t rest = 0;
    for (i = a_count; i > 0; --i) {
      rest = ((rest << 32) | a[i - 1]) % top;
      a[i - 1] = 0;
    }
    a[0] = (uint32_t)rest;
    return;
  }
  /* Shift both so that the divisor's top bit is set. */
  while (!(top & 0x80000000u)) {
    top <<= 1;
    ++shift;
  }
  carry = 0;
  for (i = 0; i < m_count; ++i) {
    uint64_t t = ((uint64_t)m[i] << shift) | carry;
    v[i] = (uint32_t)t;
    carry = t >> 32;
  }
  carry = 0;
  for (i = 0; i < a_count; ++i) {
    uint64_t t = ((uint64_t)a[i] << shift) | carry;
    a[i] = (uint32_t)t;
    carry = t >> 32;
  }
  a[a_count] = (uint32_t)carry;

  for (j = a_count; j >= m_count; --j) {
    /* Estimate this digit of the quotient from the top two digits of what
     * is left and the divisor's top one, and correct it by the next. */
    uint64_t numerator = ((uint64_t)a[j] << 32) | a[j - 1];
    uint64_t qhat, rhat, borrow;
    if (a[j] >= v[m_count - 1]) {
      qhat = 0xFFFFFFFFu;
      rhat = numerator - qhat * v[m_count - 1];
    } else {
      qhat = numerator / v[m_count - 1];
      rhat = numerator % v[m_count - 1];
    }
    while (rhat <= 0xFFFFFFFFu &&
           qhat * v[m_count - 2] > ((rhat << 32) | a[j - 2])) {
      --qhat;
      rhat += v[m_count - 1];
    }
    /* Take qhat times the divisor away. */
    carry = 0;
    borrow = 0;
    for (i = 0; i < m_count; ++i) {
      uint64_t p = qhat * v[i] + carry;
      uint64_t d = (uint64_t)a[j - m_count + i] - (uint32_t)p - borrow;
      a[j - m_count + i] = (uint32_t)d;
      carry = p >> 32;
      borrow = (d >> 32) & 1;
    }
    {
      uint64_t d = (uint64_t)a[j] - carry - borrow;
      a[j] = (uint32_t)d;
      borrow = (d >> 32) & 1;
    }
    /* One too many, rarely: put the divisor back once. */
    if (borrow) {
      carry = 0;
      for (i = 0; i < m_count; ++i) {
        uint64_t s = (uint64_t)a[j - m_count + i] + v[i] + carry;
        a[j - m_count + i] = (uint32_t)s;
        carry = s >> 32;
      }
      a[j] += (uint32_t)carry;
    }
  }
  /* Undo the shift on what is left. */
  if (shift) {
    for (i = 0; i < m_count; ++i) {
      uint32_t above = i + 1 < m_count ? a[i + 1] : 0;
      a[i] = (a[i] >> shift) | (above << (32 - shift));
    }
  }
  for (i = m_count; i <= a_count; ++i) a[i] = 0;
}

/* result = base^exponent mod modulus, all of @count digits, @count at most
 * XE_RSA_MAX_DIGITS. A modulus of zero gives zero. */
static INLINE void xe_rsa_power(uint32_t *result, const uint32_t *base,
    uint32_t exponent, const uint32_t *modulus, unsigned count) {
  uint32_t product[XE_RSA_MAX_DIGITS * 2 + 1];
  uint32_t reduced_base[XE_RSA_MAX_DIGITS + 1];
  uint32_t acc[XE_RSA_MAX_DIGITS];
  unsigned m_count = xe_rsa_length(modulus, count);
  int bit;
  memset(result, 0, (size_t)count * sizeof(uint32_t));
  if (!m_count) return;
  memcpy(reduced_base, base, (size_t)count * sizeof(uint32_t));
  reduced_base[count] = 0;
  xe_rsa_reduce(reduced_base, count, modulus, m_count);
  /* One, reduced: zero when the modulus is one. */
  memset(acc, 0, sizeof(acc));
  acc[0] = (m_count == 1 && modulus[0] == 1) ? 0 : 1;
  for (bit = 31; bit >= 0; --bit) {
    if (exponent >> bit) break;
  }
  /* The top bit of the exponent is the base itself. */
  if (bit >= 0) {
    memcpy(acc, reduced_base, (size_t)m_count * sizeof(uint32_t));
    --bit;
  }
  for (; bit >= 0; --bit) {
    xe_rsa_multiply(product, acc, acc, m_count);
    product[m_count * 2] = 0;
    xe_rsa_reduce(product, m_count * 2, modulus, m_count);
    memcpy(acc, product, (size_t)m_count * sizeof(uint32_t));
    if ((exponent >> bit) & 1) {
      xe_rsa_multiply(product, acc, reduced_base, m_count);
      product[m_count * 2] = 0;
      xe_rsa_reduce(product, m_count * 2, modulus, m_count);
      memcpy(acc, product, (size_t)m_count * sizeof(uint32_t));
    }
  }
  memcpy(result, acc, (size_t)m_count * sizeof(uint32_t));
}

static INLINE uint32_t xe_rsa_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static INLINE void xe_rsa_put_be32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

/* The console's XeCryptBnQwNeRsaPubCrypt: numbers of @qwords 64-bit words,
 * least significant word first, each word big-endian as the guest holds
 * it. Returns 0 and writes nothing for a size below XE_RSA_MIN_QWORDS or
 * above XE_RSA_MAX_QWORDS. @output may be @input. */
static INLINE int xe_rsa_public(uint8_t *output, const uint8_t *input,
    const uint8_t *modulus, uint32_t qwords, uint32_t exponent) {
  uint32_t base[XE_RSA_MAX_DIGITS];
  uint32_t mod[XE_RSA_MAX_DIGITS];
  uint32_t result[XE_RSA_MAX_DIGITS];
  unsigned count, i;
  if (qwords < XE_RSA_MIN_QWORDS || qwords > XE_RSA_MAX_QWORDS) return 0;
  count = (unsigned)qwords * 2;
  memset(base, 0, sizeof(base));
  memset(mod, 0, sizeof(mod));
  for (i = 0; i < qwords; ++i) {
    base[i * 2] = xe_rsa_be32(input + i * 8 + 4);
    base[i * 2 + 1] = xe_rsa_be32(input + i * 8);
    mod[i * 2] = xe_rsa_be32(modulus + i * 8 + 4);
    mod[i * 2 + 1] = xe_rsa_be32(modulus + i * 8);
  }
  xe_rsa_power(result, base, exponent, mod, count);
  for (i = 0; i < qwords; ++i) {
    xe_rsa_put_be32(output + i * 8 + 4, result[i * 2]);
    xe_rsa_put_be32(output + i * 8, result[i * 2 + 1]);
  }
  return 1;
}

#endif /* XENIA_LIBRETRO_CORE_RSA_H_ */
