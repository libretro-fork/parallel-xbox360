#ifndef XENIA_LIBRETRO_CORE_GDFX_H_
#define XENIA_LIBRETRO_CORE_GDFX_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_inline.h>

/* The Xbox disc file system (GDFX), read from an image that is in memory
 * whole, such as a mapped file. Nothing here allocates or copies: what is
 * found points into the image.
 *
 * A directory is a table of entries that form a binary tree, each naming
 * its left and right neighbour by its offset in the table in units of four
 * bytes. Nothing in an image is trusted: every offset is checked against
 * the table before it is read, and a walk visits no more entries than the
 * table has room for, so links that loop end the walk as damaged. */

#define XE_GDFX_SECTOR 2048
#define XE_GDFX_MAGIC "MICROSOFT*XBOX*MEDIA"
#define XE_GDFX_MAGIC_SIZE 20
#define XE_GDFX_ATTRIBUTE_DIRECTORY 0x10
/* The left link read from padding. An entry never spans sectors, so the
 * rest of a sector the next entry does not fit in is filled with 0xFF, as
 * is the one sector of an empty directory. */
#define XE_GDFX_PADDING 0xFFFF
#define XE_GDFX_ENTRY_SIZE 14
#define XE_GDFX_ROOT_SIZE_MAX (32u * 1024u * 1024u)

typedef struct xe_gdfx_partition {
  size_t game_offset;   /* Of the game partition in the image, in bytes. */
  uint32_t root_sector; /* Of the root directory in the partition. */
  uint32_t root_size;   /* In bytes. */
} xe_gdfx_partition;

typedef struct xe_gdfx_entry {
  const char *name;     /* Windows-1252, not terminated. */
  uint32_t sector;      /* Of the file or the directory's table. */
  uint32_t length;      /* In bytes. */
  uint8_t attributes;
  uint8_t name_length;
} xe_gdfx_entry;

static INLINE uint32_t xe_gdfx_le16(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static INLINE uint32_t xe_gdfx_le32(const uint8_t *p) {
  return xe_gdfx_le16(p) | (xe_gdfx_le16(p + 2) << 16);
}

static INLINE int xe_gdfx_magic_at(const uint8_t *image, size_t size,
    size_t offset) {
  return offset <= size && size - offset >= XE_GDFX_MAGIC_SIZE &&
         !memcmp(image + offset, XE_GDFX_MAGIC, XE_GDFX_MAGIC_SIZE);
}

/* The ordinal of the entry that padding at @ordinal stands in for, which
 * starts the next sector, or 0 when the padding starts a sector and there
 * is no entry. */
static INLINE uint32_t xe_gdfx_padded_ordinal(uint32_t ordinal) {
  uint32_t per_sector = XE_GDFX_SECTOR / 4;
  if (ordinal % per_sector == 0) return 0;
  return (ordinal / per_sector + 1) * per_sector;
}

/* Finds the game partition at one of the places an image can have it; the
 * last is that of a full dump of an original Xbox disc, behind its
 * DVD-Video partition. */
static INLINE int xe_gdfx_find_partition(const uint8_t *image, size_t size,
    xe_gdfx_partition *partition) {
  static const uint32_t likely[] = {0x00000000, 0x0000FB20, 0x00020600,
                                    0x02080000, 0x0FD90000, 0x18300000};
  unsigned i;
  for (i = 0; i < sizeof(likely) / sizeof(likely[0]); ++i) {
    /* The volume descriptor is sector 32 of the partition. */
    size_t at = (size_t)likely[i] + 32 * XE_GDFX_SECTOR;
    uint32_t root_size;
    if (!xe_gdfx_magic_at(image, size, at) || size - at < 28) continue;
    root_size = xe_gdfx_le32(image + at + 24);
    if (root_size < 13 || root_size > XE_GDFX_ROOT_SIZE_MAX) continue;
    partition->game_offset = likely[i];
    partition->root_sector = xe_gdfx_le32(image + at + 20);
    partition->root_size = root_size;
    return 1;
  }
  return 0;
}

/* Where in the image @length bytes at @sector of the partition lie, or
 * NULL when they are not all inside it. */
static INLINE const uint8_t *xe_gdfx_data(const uint8_t *image, size_t size,
    const xe_gdfx_partition *partition, uint32_t sector, uint32_t length) {
  uint64_t offset = (uint64_t)partition->game_offset +
                    (uint64_t)sector * XE_GDFX_SECTOR;
  if (offset > size || size - offset < length) return NULL;
  return image + (size_t)offset;
}

/* A directory's entries in the order of its tree: left, the entry, right.
 * The walk keeps the entries it has still to come back to in @stack, which
 * the caller gives; one that needs more than @capacity ends as damaged. No
 * tree needs more than XE_GDFX_WALK_STACK_MAX. */
typedef struct xe_gdfx_walk {
  const uint8_t *table;
  size_t size;
  uint32_t *stack;
  size_t depth, capacity;
  size_t budget;    /* Entries the table still has room for. */
  uint32_t current; /* The ordinal to go down from next. */
  int has_current;
  int damaged;
} xe_gdfx_walk;

/* Links are 16 bits and padding reaches at most the sector after, and no
 * entry takes less than 16 bytes with its name and alignment. */
#define XE_GDFX_WALK_REACH (0x10000u * 4u + XE_GDFX_SECTOR)
#define XE_GDFX_WALK_STACK_MAX (XE_GDFX_WALK_REACH / 16u + 1u)

static INLINE void xe_gdfx_walk_init(xe_gdfx_walk *walk, const uint8_t *table,
    size_t size, uint32_t *stack, size_t capacity) {
  walk->table = table;
  walk->size = size;
  walk->stack = stack;
  walk->depth = 0;
  walk->capacity = capacity;
  walk->budget =
      (size < XE_GDFX_WALK_REACH ? size : XE_GDFX_WALK_REACH) / 16 + 1;
  walk->current = 0;
  walk->has_current = 1;
  walk->damaged = 0;
}

/* The next entry: 1 with @entry filled, or 0 at the end, which is the
 * table's end if `damaged` is clear and the first thing wrong if set. */
static INLINE int xe_gdfx_walk_next(xe_gdfx_walk *walk, xe_gdfx_entry *entry) {
  const uint8_t *p;
  uint32_t ordinal, link;
  for (;;) {
    while (walk->has_current) {
      size_t offset = (size_t)walk->current * 4;
      /* Padding needs only its two bytes to be there. */
      if (offset > walk->size || walk->size - offset < 2) goto damaged;
      p = walk->table + offset;
      link = xe_gdfx_le16(p);
      if (link == XE_GDFX_PADDING) {
        walk->current = xe_gdfx_padded_ordinal(walk->current);
        /* Padding from a sector's start: an empty directory, or nothing
         * after the last entry. */
        if (!walk->current || (size_t)walk->current * 4 >= walk->size)
          walk->has_current = 0;
        continue;
      }
      if (walk->size - offset < XE_GDFX_ENTRY_SIZE ||
          walk->size - offset - XE_GDFX_ENTRY_SIZE < p[13])
        goto damaged;
      if (!walk->budget || walk->depth == walk->capacity) goto damaged;
      --walk->budget;
      walk->stack[walk->depth++] = walk->current;
      walk->current = link;
      walk->has_current = link != 0;
    }
    if (!walk->depth) return 0;
    ordinal = walk->stack[--walk->depth];
    p = walk->table + (size_t)ordinal * 4;
    link = xe_gdfx_le16(p + 2);
    walk->current = link;
    walk->has_current = link != 0;
    entry->sector = xe_gdfx_le32(p + 4);
    entry->length = xe_gdfx_le32(p + 8);
    entry->attributes = p[12];
    entry->name_length = p[13];
    entry->name = (const char *)p + XE_GDFX_ENTRY_SIZE;
    return 1;
  }
damaged:
  walk->damaged = 1;
  walk->has_current = 0;
  walk->depth = 0;
  return 0;
}

/* The file in the root directory with this name, compared without regard
 * to ASCII case: 1 with @found filled, or 0. */
static INLINE int xe_gdfx_find_root_file(const uint8_t *image, size_t size,
    const xe_gdfx_partition *partition, const char *name,
    xe_gdfx_entry *found) {
  uint32_t stack[128];
  xe_gdfx_walk walk;
  size_t name_length = strlen(name), i;
  const uint8_t *table = xe_gdfx_data(image, size, partition,
      partition->root_sector, partition->root_size);
  if (!table) return 0;
  xe_gdfx_walk_init(&walk, table, partition->root_size, stack,
      sizeof(stack) / sizeof(stack[0]));
  while (xe_gdfx_walk_next(&walk, found)) {
    if ((found->attributes & XE_GDFX_ATTRIBUTE_DIRECTORY) ||
        found->name_length != name_length)
      continue;
    for (i = 0; i < name_length; ++i) {
      unsigned a = (unsigned char)found->name[i], b = (unsigned char)name[i];
      if (a - 'A' < 26u) a += 32;
      if (b - 'A' < 26u) b += 32;
      if (a != b) break;
    }
    if (i == name_length) return 1;
  }
  return 0;
}

#endif
