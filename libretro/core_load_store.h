/* Loads and stores of machine code: how a value gets from a register to memory
 * the host refused, or back. Of both processors, whichever this is built for.
 * Where the memory is comes with the fault, so that is not decoded.
 * MSVC C89. */
#ifndef XE_CORE_LOAD_STORE_H
#define XE_CORE_LOAD_STORE_H
#include <stdint.h>
#include <string.h>
#include <retro_inline.h>

#define XE_VALUE_REGISTER 0
#define XE_VALUE_VECTOR 1
#define XE_VALUE_CONSTANT 2 /* a load drops what it read */

typedef struct xe_load_store
{
   uint8_t length; /* of the instruction */
   uint8_t loads;
   uint8_t size; /* of the value, 4 or 8 bytes */
   uint8_t swaps; /* its bytes on the way */
   uint8_t value; /* one of the above */
   uint8_t index; /* of the register */
   /* AArch64: the register with the address, 31 for the stack pointer, that
    * gets |advance| added after the value is where it goes. */
   uint8_t base;
   int16_t advance;
   uint64_t constant;
} xe_load_store;

/* MOV and MOVBE of general registers, and MOV of a constant to memory. */
static INLINE int xe_decode_x64(const uint8_t *code, xe_load_store *out)
{
   const uint8_t *at = code;
   unsigned rex = 0, modrm, mod;
   memset(out, 0, sizeof(*out));
   if ((*at & 0xF0) == 0x40) rex = *at++;
   out->size = rex & 8 ? 8 : 4;
   if (at[0] == 0x0F && at[1] == 0x38 && (at[2] & 0xFE) == 0xF0)
   {
      out->loads = at[2] == 0xF0;
      out->swaps = 1;
      at += 3;
   }
   else if (*at == 0x89 || *at == 0x8B) out->loads = *at++ == 0x8B;
   else if (*at == 0xC7)
   {
      out->value = XE_VALUE_CONSTANT;
      ++at;
   }
   else return 0;
   modrm = *at++;
   mod = modrm >> 6;
   if (mod == 3) return 0; /* no memory */
   if (out->value == XE_VALUE_CONSTANT && (modrm & 0x38)) return 0;
   out->index = (uint8_t)((modrm >> 3 & 7) | (rex & 4 ? 8 : 0));
   if ((modrm & 7) == 4)
   {
      const unsigned sib = *at++;
      if (mod == 0 && (sib & 7) == 5) at += 4;
   }
   else if (mod == 0 && (modrm & 7) == 5) at += 4;
   if (mod == 1) at += 1;
   else if (mod == 2) at += 4;
   if (out->value == XE_VALUE_CONSTANT)
   {
      const uint32_t low = (uint32_t)at[0] | (uint32_t)at[1] << 8 |
         (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
      out->constant = low;
      if (out->size == 8 && (low & 0x80000000u))
         out->constant |= (uint64_t)0xFFFFFFFFu << 32;
      at += 4;
   }
   out->length = (uint8_t)(at - code);
   return 1;
}

/* LDR and STR of a W, X, S or D register, with any address but a literal's. */
static INLINE int xe_decode_arm64(uint32_t code, xe_load_store *out)
{
   const unsigned size = code >> 30, form = code >> 10 & 3;
   memset(out, 0, sizeof(*out));
   if ((code & 0x3A000000u) != 0x38000000u || size < 2 || (code & 0x00800000u))
      return 0;
   out->length = 4;
   out->loads = code >> 22 & 1;
   out->size = (uint8_t)(1u << size);
   out->index = code & 31;
   out->base = code >> 5 & 31;
   if (code & 0x04000000u) out->value = XE_VALUE_VECTOR;
   else if (out->index == 31) out->value = XE_VALUE_CONSTANT;
   if (code & 0x01000000u) return 1; /* an offset that is not negative */
   if (code & 0x00200000u)
      /* A register's. One of less than 32 bits is no instruction. */
      return form == 2 && (code & 0x4000u);
   if (form == 2) return 0; /* for a kernel, on behalf of a program */
   if (form)
      out->advance = (int16_t)((int)(code >> 12 & 0x1FF) -
            (int)(code >> 11 & 0x200));
   return 1;
}

static INLINE uint32_t xe_word_turned(uint32_t value)
{
   return value >> 24 | (value >> 8 & 0xFF00) | (value & 0xFF00) << 8 |
      value << 24;
}

/* What such a load leaves in the register where the guest has these words, each
 * with its first byte the highest. */
static INLINE uint64_t xe_value_from_words(uint32_t first, uint32_t second,
      unsigned size, int swaps)
{
   if (swaps) return size == 8 ? (uint64_t)first << 32 | second : first;
   first = xe_word_turned(first);
   return size == 8 ? (uint64_t)xe_word_turned(second) << 32 | first : first;
}

/* And what such a store leaves for the guest. */
static INLINE void xe_words_from_value(uint64_t value, unsigned size,
      int swaps, uint32_t *words)
{
   const uint32_t low = (uint32_t)value, high = (uint32_t)(value >> 32);
   words[0] = !swaps ? xe_word_turned(low) : size == 8 ? high : low;
   words[1] = size != 8 ? 0 : swaps ? low : xe_word_turned(high);
}

/* What an AArch64 instruction that touches memory does there: 1 if it writes,
 * 0 if it only reads, and -1 if it is none of those. One that does both
 * writes. For hosts that do not say what a fault was. */
static INLINE int xe_arm64_writes(uint32_t code)
{
   const int loads = code >> 22 & 1;
   if ((code & 0x3B000000u) == 0x18000000u) return 0; /* a literal */
   /* Caches by address, of which memset takes DC ZVA. */
   if ((code & 0xFFF80000u) == 0xD5080000u) return 1;
   if ((code & 0x0A000000u) != 0x08000000u) return -1;
   if ((code & 0x3A000000u) == 0x28000000u) return !loads; /* a pair */
   if ((code & 0x3F000000u) == 0x08000000u) /* exclusive, ordered, CAS */
      return (code & 0x3FA00000u) == 0x08A00000u || !loads;
   if ((code & 0x3F200C00u) == 0x38200000u) /* LDADD to SWP */
      return (code & 0xFFFC00u) != 0xBFC000u; /* but LDAPR */
   if ((code & 0xBE000000u) == 0x0C000000u) return !loads; /* LD1 - ST4 */
   /* LDAPUR and STLUR are beside those with an offset. */
   if ((code & 0x3A000000u) != 0x38000000u && (code & 0x3B200000u) != 0x19000000u)
      return -1;
   if (code & 0x04000000u) return !loads; /* a vector's, all of 16 bytes too */
   return !(code & 0x00C00000u); /* the others load, sign and all, or PRFM */
}

#endif
