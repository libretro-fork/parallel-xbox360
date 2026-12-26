/* The host's samplers by the parameters they are made for, looked up for each
 * sampler of each draw. A table of fixed size, used by the GPU thread alone.
 *
 * What is there keeps its index until it is dropped, and without drops the
 * indices count up from 0: Direct3D 12 has them as places in its heap. Vulkan
 * drops the one unused for longest once the device has room for no more, for
 * which they are linked in the order of their last submission. */
#ifndef XE_CORE_SAMPLER_TABLE_H
#define XE_CORE_SAMPLER_TABLE_H

#include <string.h>

#include <retro_inline.h>
#include <stdint.h>

#define XE_SAMPLERS 4096
#define XE_SAMPLER_NONE 0xFFFFFFFFu
#define XE_SAMPLER_PLACES (XE_SAMPLERS * 2)

typedef struct xe_sampler_entry {
  uint64_t handle; /* the user's */
  uint64_t submission;
  uint32_t key;
  uint16_t older; /* index + 1, 0 for none */
  uint16_t newer; /* the same; the next of the dropped ones */
} xe_sampler_entry;

/* Zeroes are an empty one. */
typedef struct xe_sampler_table {
  uint32_t count;
  uint32_t made;    /* indices ever given out */
  uint16_t dropped; /* index + 1 of one to give out again */
  uint16_t oldest;
  uint16_t newest;
  uint16_t places[XE_SAMPLER_PLACES]; /* index + 1 by hash, 0 for none */
  xe_sampler_entry entries[XE_SAMPLERS];
} xe_sampler_table;

static INLINE void xe_sampler_table_clear(xe_sampler_table *table) {
  table->count = 0;
  table->made = 0;
  table->dropped = 0;
  table->oldest = 0;
  table->newest = 0;
  memset(table->places, 0, sizeof(table->places));
}

static INLINE uint32_t xe_sampler_place(uint32_t key) {
  return (uint32_t)(key * 0x9E3779B1u) >> 19;
}

/* Its index, or XE_SAMPLER_NONE. */
static INLINE uint32_t xe_sampler_find(const xe_sampler_table *table,
    uint32_t key) {
  uint32_t place = xe_sampler_place(key), index;
  while ((index = table->places[place]) != 0) {
    if (table->entries[index - 1].key == key) return index - 1;
    place = (place + 1) & (XE_SAMPLER_PLACES - 1);
  }
  return XE_SAMPLER_NONE;
}

static INLINE void xe_sampler_unlink(xe_sampler_table *table, uint32_t index) {
  const xe_sampler_entry *entry = &table->entries[index];
  if (entry->older) table->entries[entry->older - 1].newer = entry->newer;
  else table->oldest = entry->newer;
  if (entry->newer) table->entries[entry->newer - 1].older = entry->older;
  else table->newest = entry->older;
}

static INLINE void xe_sampler_link(xe_sampler_table *table, uint32_t index) {
  xe_sampler_entry *entry = &table->entries[index];
  entry->older = table->newest;
  entry->newer = 0;
  if (table->newest) table->entries[table->newest - 1].newer =
      (uint16_t)(index + 1);
  else table->oldest = (uint16_t)(index + 1);
  table->newest = (uint16_t)(index + 1);
}

/* One that is there is used by the submission, the last there is. */
static INLINE void xe_sampler_use(xe_sampler_table *table, uint32_t index,
    uint64_t submission) {
  xe_sampler_entry *entry = &table->entries[index];
  if (entry->submission == submission) return;
  entry->submission = submission;
  if (!entry->newer) return;
  xe_sampler_unlink(table, index);
  xe_sampler_link(table, index);
}

/* For a key that is not there. Its index, or XE_SAMPLER_NONE if it is full. */
static INLINE uint32_t xe_sampler_add(xe_sampler_table *table, uint32_t key,
    uint64_t handle, uint64_t submission) {
  uint32_t place = xe_sampler_place(key), index;
  xe_sampler_entry *entry;
  if (table->dropped) {
    index = table->dropped - 1u;
    table->dropped = table->entries[index].newer;
  } else {
    if (table->made == XE_SAMPLERS) return XE_SAMPLER_NONE;
    index = table->made++;
  }
  entry = &table->entries[index];
  entry->handle = handle;
  entry->submission = submission;
  entry->key = key;
  while (table->places[place])
    place = (place + 1) & (XE_SAMPLER_PLACES - 1);
  table->places[place] = (uint16_t)(index + 1);
  xe_sampler_link(table, index);
  ++table->count;
  return index;
}

/* The one used last the longest ago, or null. */
static INLINE const xe_sampler_entry *xe_sampler_oldest(
    const xe_sampler_table *table) {
  return table->oldest ? &table->entries[table->oldest - 1] : NULL;
}

/* That one, which is there. */
static INLINE void xe_sampler_drop_oldest(xe_sampler_table *table) {
  const uint32_t mask = XE_SAMPLER_PLACES - 1;
  const uint32_t index = table->oldest - 1u;
  uint32_t hole = xe_sampler_place(table->entries[index].key), place;
  while (table->places[hole] != index + 1) hole = (hole + 1) & mask;
  /* Those behind it move up unless that is before where they are looked for. */
  for (place = (hole + 1) & mask; table->places[place];
      place = (place + 1) & mask) {
    const uint32_t wanted =
        xe_sampler_place(table->entries[table->places[place] - 1].key);
    if (((place - wanted) & mask) < ((place - hole) & mask)) continue;
    table->places[hole] = table->places[place];
    hole = place;
  }
  table->places[hole] = 0;
  xe_sampler_unlink(table, index);
  table->entries[index].newer = table->dropped;
  table->dropped = (uint16_t)(index + 1);
  --table->count;
}

/* The submission after which the @count oldest can be dropped. */
static INLINE uint64_t xe_sampler_await(const xe_sampler_table *table,
    uint32_t count) {
  uint32_t index = table->oldest;
  if (!count || !index) return 0;
  while (--count && table->entries[index - 1].newer)
    index = table->entries[index - 1].newer;
  return table->entries[index - 1].submission;
}

#endif
