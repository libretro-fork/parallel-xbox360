/* SSA names of what a texture fetch gets from the constants alone, lent to the
 * next fetch of the same texture that they dominate. One translator owns this,
 * and empties it where control flow merges. MSVC C89. */
#ifndef XE_CORE_TEXTURE_UNIFORMS_H
#define XE_CORE_TEXTURE_UNIFORMS_H
#include <stdint.h>
#include <retro_inline.h>
#define XE_TEXTURE_UNIFORMS_IDS 6
#define XE_TEXTURE_UNIFORMS_CAPACITY 32
enum { XE_TEXTURE_UNIFORMS_SIZE, XE_TEXTURE_UNIFORMS_SIGNS,
   XE_TEXTURE_UNIFORMS_RESULT, XE_TEXTURE_UNIFORMS_LOD,
   XE_TEXTURE_UNIFORMS_SNAP };
typedef struct xe_texture_uniforms_entry {
   uint32_t key;
   uint32_t id[XE_TEXTURE_UNIFORMS_IDS];
} xe_texture_uniforms_entry;
typedef struct xe_texture_uniforms {
   unsigned count;
   xe_texture_uniforms_entry entries[XE_TEXTURE_UNIFORMS_CAPACITY];
} xe_texture_uniforms;
/* @variant is everything else that the code depends on, below 2^24. */
static INLINE uint32_t xe_texture_uniforms_key(unsigned kind,
      unsigned fetch_constant, uint32_t variant)
{
   return (uint32_t)kind | ((uint32_t)(fetch_constant & 31) << 3) | (variant << 8);
}
static INLINE const uint32_t *xe_texture_uniforms_find(
      const xe_texture_uniforms *uniforms, uint32_t key)
{
   unsigned i;
   for (i = 0; i < uniforms->count; ++i)
      if (uniforms->entries[i].key == key) return uniforms->entries[i].id;
   return 0;
}
/* When full the later ones just are not shared. */
static INLINE void xe_texture_uniforms_add(xe_texture_uniforms *uniforms,
      uint32_t key, const uint32_t *id, unsigned count)
{
   xe_texture_uniforms_entry *entry;
   unsigned i;
   if (uniforms->count >= XE_TEXTURE_UNIFORMS_CAPACITY) return;
   entry = &uniforms->entries[uniforms->count++];
   entry->key = key;
   for (i = 0; i < XE_TEXTURE_UNIFORMS_IDS; ++i) entry->id[i] = i < count ? id[i] : 0;
}
#endif
