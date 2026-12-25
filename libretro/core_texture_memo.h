/* The textures the last draws used, by key, in front of the map that has them
 * all: one place for each key, taken by whoever came last. The keys are here,
 * so neither a miss nor another texture's place reads the texture. MSVC C89. */
#ifndef XE_CORE_TEXTURE_MEMO_H
#define XE_CORE_TEXTURE_MEMO_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <retro_inline.h>

#define XE_TEXTURE_MEMO_PLACES 512u /* a power of two */

typedef struct xe_texture_memo_place {
  uint32_t key[4];
  void *texture; /* NULL: free */
} xe_texture_memo_place;

typedef struct xe_texture_memo {
  xe_texture_memo_place places[XE_TEXTURE_MEMO_PLACES];
} xe_texture_memo;

static INLINE xe_texture_memo_place *xe_texture_memo_at(xe_texture_memo *memo,
    const uint32_t key[4])
{
  /* Textures of one size differ in a few bits of the page number only. The
   * upper half of a product is where every bit below it has its say, so it is
   * folded into the lower one before the next. */
  uint64_t mixed = (((uint64_t)key[1] << 32) | key[0]) *
      (((uint64_t)0x9E3779B9u << 32) | 0x7F4A7C15u);
  mixed ^= mixed >> 32;
  mixed ^= ((uint64_t)key[3] << 32) | key[2];
  mixed *= ((uint64_t)0xC2B2AE3Du << 32) | 0x27D4EB4Fu;
  return &memo->places[(uint32_t)(mixed >> 48) & (XE_TEXTURE_MEMO_PLACES - 1)];
}

static INLINE void xe_texture_memo_clear(xe_texture_memo *memo)
{
  memset(memo, 0, sizeof(*memo));
}

/* NULL if it is not remembered. */
static INLINE void *xe_texture_memo_find(xe_texture_memo *memo,
    const uint32_t key[4])
{
  const xe_texture_memo_place *place = xe_texture_memo_at(memo, key);
  return place->texture && !memcmp(place->key, key, sizeof(place->key))
      ? place->texture : NULL;
}

static INLINE void xe_texture_memo_put(xe_texture_memo *memo,
    const uint32_t key[4], void *texture)
{
  xe_texture_memo_place *place = xe_texture_memo_at(memo, key);
  memcpy(place->key, key, sizeof(place->key));
  place->texture = texture;
}

/* Before the texture goes. */
static INLINE void xe_texture_memo_forget(xe_texture_memo *memo,
    const uint32_t key[4])
{
  if (xe_texture_memo_find(memo, key))
    xe_texture_memo_at(memo, key)->texture = NULL;
}

#endif
