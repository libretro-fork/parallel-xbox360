#include "core_zarchive.h"
#include "core_file.h"
#include <stdlib.h>
#include <string.h>
#include <retro_atomic.h>
#include <rthreads/retro_eventcount.h>
#include <encodings/rzstd.h>

#define BLOCK_SIZE 65536U
#ifdef XE_ZAR_TEST_PLACES /* so few that threads have to wait for one */
#define CACHE_COUNT XE_ZAR_TEST_PLACES
#define WORKSPACES 1U
#else
#define CACHE_COUNT 64U
#define WORKSPACES 4U
#endif
#define HINTS 128U
#if defined(_MSC_VER)
#define ZAR_NOINLINE __declspec(noinline)
#elif defined(__GNUC__)
#define ZAR_NOINLINE __attribute__((noinline))
#else
#define ZAR_NOINLINE
#endif
typedef struct zar_section {
  uint64_t offset, size;
  const uint8_t *data;
  uint8_t *owned;
} zar_section;
/* What a thread decodes with. */
typedef struct zar_workspace {
  retro_atomic_int_t taken;
  rzstd_decoder_t *decoder;
  uint8_t *compressed;
} zar_workspace;
/* A place in the cache: whose block it has, + 1, above the lowest 16 bits, and
 * how many read from it, with a bit for when someone waits for a place. Or that
 * it is being filled, which is for one thread, that has it then. */
#define FILLING 0x8000U
#define WANTED 0x4000U
#define READERS 0x3fffU
struct xe_zar {
  xe_file *file;
  zar_section sections[4];
  uint32_t nodes;
  uint64_t blocks;
  const uint8_t *mapping;
  retro_atomic_ptr_t cache_data;
  retro_atomic_64_t states[CACHE_COUNT];
  retro_atomic_int_t used[CACHE_COUNT]; /* when, by the clock */
  retro_atomic_int_t clock;             /* of blocks that were put there */
  retro_atomic_int_t hints[HINTS]; /* where a block was put last */
  zar_workspace workspaces[WORKSPACES];
  retro_atomic_int_t file_taken; /* one that is not mapped has a cursor */
  retro_eventcount_t changed;    /* any of the above is free, or filled */
  int ready;
};
static uint32_t be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
      ((uint32_t)p[2] << 8) | p[3];
}
static uint64_t be64(const uint8_t *p) {
  return ((uint64_t)be32(p) << 32) | be32(p + 4);
}
static const uint8_t *node_ptr(const xe_zar *r, uint32_t node) {
  return r->sections[3].data + (size_t)node * 16;
}
int xe_zar_type(const xe_zar *r, uint32_t node) {
  if (!r || node >= r->nodes) return -1;
  return (node_ptr(r, node)[0] & 0x80) != 0;
}
static uint64_t node_offset(const uint8_t *n) {
  return be32(n + 4) | ((uint64_t)(be32(n + 12) & 0xffff) << 32);
}
static uint64_t node_size(const uint8_t *n) {
  return be32(n + 8) | ((uint64_t)(be32(n + 12) & 0xffff0000U) << 16);
}
static int name_get(const xe_zar *r, uint32_t node, const char **name, size_t *size) {
  const zar_section *s = &r->sections[2];
  uint32_t offset = be32(node_ptr(r, node)) & 0x7fffffffU;
  size_t length;
  *name = ""; *size = 0;
  if (offset == 0x7fffffffU) return node == 0;
  if (offset >= s->size) return 0;
  length = s->data[offset] & 0x7f;
  if (s->data[offset++] & 0x80) {
    if (offset >= s->size) return 0;
    length |= (size_t)s->data[offset++] << 7;
  }
  if (length > s->size - offset) return 0;
  *name = (const char *)s->data + offset; *size = length;
  return 1;
}
uint64_t xe_zar_size(const xe_zar *r, uint32_t node) {
  return xe_zar_type(r, node) == 1 ? node_size(node_ptr(r, node)) : 0;
}
uint32_t xe_zar_count(const xe_zar *r, uint32_t node) {
  return xe_zar_type(r, node) == 0 ? be32(node_ptr(r, node) + 8) : 0;
}
int xe_zar_entry_get(const xe_zar *r, uint32_t node, uint32_t index,
    xe_zar_entry *out) {
  uint32_t child;
  if (!out || index >= xe_zar_count(r, node)) return 0;
  child = be32(node_ptr(r, node) + 4) + index;
  if (child >= r->nodes || !name_get(r, child, &out->name, &out->name_size)) return 0;
  out->is_file = xe_zar_type(r, child);
  out->size = out->is_file ? xe_zar_size(r, child) : 0;
  return out->name_size != 0;
}
static int equal_name(const char *a, const char *b, size_t length) {
  size_t i;
  unsigned x, y;
  for (i = 0; i < length; ++i) {
    x = (unsigned char)a[i]; y = (unsigned char)b[i];
    if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
    if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
    if (x != y) return 0;
  }
  return 1;
}
uint32_t xe_zar_lookup(const xe_zar *r, const char *path, size_t length,
    int allow_file, int allow_directory) {
  uint32_t current = 0, first, count, i;
  size_t part, name_size;
  const char *name;
  int found, type;
  if (!r || (!path && length)) return XE_ZAR_INVALID;
  while (length) {
    while (length && (*path == '/' || *path == '\\')) { ++path; --length; }
    if (!length) break;
    if (xe_zar_type(r, current) != 0) return XE_ZAR_INVALID;
    for (part = 0; part < length && path[part] != '/' && path[part] != '\\'; ++part) {}
    first = be32(node_ptr(r, current) + 4); count = xe_zar_count(r, current);
    found = 0;
    for (i = 0; i < count; ++i) {
      if (name_get(r, first + i, &name, &name_size) && name_size == part &&
          equal_name(name, path, part)) { current = first + i; found = 1; break; }
    }
    if (!found) return XE_ZAR_INVALID;
    path += part; length -= part;
  }
  type = xe_zar_type(r, current);
  return (type == 1 ? allow_file : allow_directory) ? current : XE_ZAR_INVALID;
}
static int section_load(xe_zar *r, zar_section *s) {
  if (s->size > (size_t)-1) return 0;
  if (!s->size) { s->data = (const uint8_t *)""; return 1; }
  s->data = xe_file_view(r->file, s->offset, (size_t)s->size);
  if (s->data) return 1;
  s->owned = (uint8_t *)malloc((size_t)s->size);
  if (!s->owned || !xe_file_read(r->file, s->offset, s->owned, (size_t)s->size)) return 0;
  s->data = s->owned;
  return 1;
}
static int tree_validate(const xe_zar *r) {
  uint32_t *parents;
  uint32_t i, j, start, count, next;
  uint64_t offset, size, capacity = r->blocks * BLOCK_SIZE;
  const uint8_t *n;
  const char *name;
  size_t length;
  int good = 0;
  /* The addressable 16-byte node table already bounds this 4-byte array. */
  if (xe_zar_type(r, 0) != 0) return 0;
  parents = (uint32_t *)malloc((size_t)r->nodes * sizeof(*parents));
  if (!parents) return 0;
  for (i = 0; i < r->nodes; ++i) parents[i] = XE_ZAR_INVALID;
  parents[0] = 0;
  for (i = 0; i < r->nodes; ++i) {
    n = node_ptr(r, i);
    if (!name_get(r, i, &name, &length) || (i == 0 ? length != 0 : length == 0)) goto done;
    if (i && (memchr(name, '/', length) || memchr(name, '\\', length) || memchr(name, 0, length))) goto done;
    if (n[0] & 0x80) {
      offset = node_offset(n); size = node_size(n);
      if (offset > capacity || size > capacity - offset) goto done;
    } else {
      start = be32(n + 4); count = be32(n + 8);
      if (start > r->nodes || count > r->nodes - start) goto done;
      for (j = start; j < start + count; ++j) {
        if (parents[j] != XE_ZAR_INVALID) goto done;
        parents[j] = i;
      }
    }
  }
  /* Each node has exactly one parent, and every chain must reach root.
   * Temporary marking and path compression make this linear without recursion. */
  for (i = 1; i < r->nodes; ++i) if (parents[i] == XE_ZAR_INVALID) goto done;
  for (i = 1; i < r->nodes; ++i) {
    j = i;
    while (parents[j] != 0) {
      if (parents[j] & 0x80000000U) goto done;
      next = parents[j]; parents[j] |= 0x80000000U; j = next;
    }
    j = i;
    while (parents[j] & 0x80000000U) {
      next = parents[j] & 0x7fffffffU; parents[j] = 0; j = next;
    }
  }
  good = 1;
done:
  free(parents);
  return good;
}
xe_zar *xe_zar_open(const char *path) {
  uint8_t footer[144];
  xe_zar *r;
  uint64_t size, offset, length;
  unsigned i;
  r = (xe_zar *)calloc(1, sizeof(*r));
  if (!r) return NULL;
  r->file = xe_file_open(path);
  if (!r->file) goto fail;
  size = xe_file_size(r->file);
  if (size <= sizeof(footer) || !xe_file_read(r->file, size - sizeof(footer), footer, sizeof(footer))) goto fail;
  if (be32(footer + 140) != 0x169f52d6U || be32(footer + 136) != 0x61bf3a01U || be64(footer + 128) != size) goto fail;
  for (i = 0; i < 6; ++i) {
    offset = be64(footer + i * 16); length = be64(footer + i * 16 + 8);
    if (offset > size || length > size - offset) goto fail;
    if (i < 4) { r->sections[i].offset = offset; r->sections[i].size = length; }
  }
  if (!r->sections[1].size || r->sections[1].size > 0xffffffffU || r->sections[1].size % 40 ||
      r->sections[2].size > 0x7fffffffU || !r->sections[3].size ||
      r->sections[3].size > 0xffffffffU || r->sections[3].size % 16) goto fail;
  r->nodes = (uint32_t)(r->sections[3].size / 16);
  r->blocks = r->sections[1].size / 40 * 16;
  for (i = 1; i < 4; ++i) if (!section_load(r, &r->sections[i])) goto fail;
  if (size <= (size_t)-1) r->mapping = xe_file_view(r->file, 0, (size_t)size);
  if (!tree_validate(r)) goto fail;
  if (!retro_eventcount_init(&r->changed)) goto fail;
  r->ready = 1;
  retro_atomic_ptr_init(&r->cache_data, NULL);
  retro_atomic_int_init(&r->clock, 0);
  retro_atomic_int_init(&r->file_taken, 0);
  for (i = 0; i < CACHE_COUNT; ++i) {
    retro_atomic_64_init(&r->states[i], 0);
    retro_atomic_int_init(&r->used[i], 0);
  }
  for (i = 0; i < HINTS; ++i) retro_atomic_int_init(&r->hints[i], 0);
  for (i = 0; i < WORKSPACES; ++i) retro_atomic_int_init(&r->workspaces[i].taken, 0);
  return r;
fail:
  xe_zar_close(r);
  return NULL;
}
void xe_zar_close(xe_zar *r) {
  unsigned i;
  if (!r) return;
  if (r->ready) {
    free(retro_atomic_load_relaxed_ptr(&r->cache_data));
    retro_eventcount_free(&r->changed);
  }
  for (i = 0; i < WORKSPACES; ++i) {
    rzstd_decoder_free(r->workspaces[i].decoder);
    free(r->workspaces[i].compressed);
  }
  for (i = 1; i < 4; ++i) free(r->sections[i].owned);
  xe_file_close(r->file);
  free(r);
}
static int block_location(const xe_zar *r, uint64_t block, uint64_t *offset, size_t *size) {
  const uint8_t *record;
  uint64_t relative;
  unsigned sub, i;
  uint32_t prefix = 0;
  if (block >= r->blocks) return 0;
  record = r->sections[1].data + (size_t)(block / 16) * 40;
  relative = be64(record); sub = (unsigned)(block % 16);
  for (i = 0; i < sub; ++i) {
    prefix += ((unsigned)record[8 + i * 2] << 8) + record[9 + i * 2] + 1;
  }
  *size = ((size_t)record[8 + sub * 2] << 8) + record[9 + sub * 2] + 1;
  /* At most sixteen 64 KiB lengths: prefix + size cannot overflow unsigned.
   * Check once before adding an untrusted 64-bit base or publishing a view. */
  if (relative > r->sections[0].size || prefix + *size > r->sections[0].size - relative) return 0;
  *offset = r->sections[0].offset + relative + prefix;
  return 1;
}
static ZAR_NOINLINE const uint8_t *raw_range(const xe_zar *r, uint64_t position, uint64_t count) {
  const uint8_t *record;
  uint64_t block, location, first = 0, next = 0, remaining = count;
  size_t within, step, size;
  unsigned sub;
  if (!r->mapping) return NULL;
  block = position / BLOCK_SIZE; within = (size_t)(position % BLOCK_SIZE);
  while (remaining) {
    if (block >= r->blocks) return NULL;
    record = r->sections[1].data + (size_t)(block / 16) * 40;
    sub = (unsigned)(block % 16);
    /* Classify first: compressed cache hits need no prefix scan. */
    if (record[8 + sub * 2] != 255 || record[9 + sub * 2] != 255) return NULL;
    if (!block_location(r, block, &location, &size)) return NULL;
    if (remaining == count) first = location + within;
    else if (location != next) return NULL;
    step = BLOCK_SIZE - within;
    if (step > remaining) step = (size_t)remaining;
    remaining -= step; next = location + BLOCK_SIZE; within = 0; ++block;
  }
  /* Every complete physical block was checked inside the data section, and
   * adjacency proves the whole requested span lies in this owned mapping.
   * No decoder, cursor, cache state or publication is touched by this path. */
  return r->mapping + (size_t)first;
}
/* Until @taken is the caller's. Each is taken for one block at most, and only
 * by threads that need not wait for another then. */
static void take(xe_zar *r, retro_atomic_int_t *taken) {
  while (!retro_atomic_cas_int(taken, 0, 1)) {
    const int key = retro_eventcount_prepare_wait(&r->changed);
    if (retro_atomic_load_acquire_int(taken))
      retro_eventcount_commit_wait(&r->changed, key);
    else
      retro_eventcount_cancel_wait(&r->changed);
  }
}
static void give(xe_zar *r, retro_atomic_int_t *taken) {
  retro_atomic_store_release_int(taken, 0);
  retro_eventcount_notify(&r->changed);
}
static zar_workspace *workspace_take(xe_zar *r) {
  unsigned i;
  for (;;) {
    int key;
    for (i = 0; i < WORKSPACES; ++i)
      if (retro_atomic_cas_int(&r->workspaces[i].taken, 0, 1)) return &r->workspaces[i];
    key = retro_eventcount_prepare_wait(&r->changed);
    for (i = 0; i < WORKSPACES; ++i)
      if (!retro_atomic_load_acquire_int(&r->workspaces[i].taken)) break;
    if (i == WORKSPACES) retro_eventcount_commit_wait(&r->changed, key);
    else retro_eventcount_cancel_wait(&r->changed);
  }
}
static int file_read(xe_zar *r, uint64_t offset, uint8_t *out, size_t size) {
  int good;
  take(r, &r->file_taken);
  good = xe_file_read(r->file, offset, out, size);
  give(r, &r->file_taken);
  return good;
}
/* A whole block, to the cache or to where it is wanted. */
static int block_decode(xe_zar *r, uint64_t offset, size_t size, uint8_t *output) {
  zar_workspace *w;
  const uint8_t *input;
  size_t decoded = 0;
  int good = 0;
  if (size == BLOCK_SIZE) return file_read(r, offset, output, size);
  w = workspace_take(r);
  input = xe_file_view(r->file, offset, size);
  if (!input) {
    if (!w->compressed) w->compressed = (uint8_t *)malloc(BLOCK_SIZE);
    if (w->compressed && file_read(r, offset, w->compressed, size)) input = w->compressed;
  }
  if (input && !w->decoder) w->decoder = rzstd_decoder_new();
  if (input && w->decoder)
    good = rzstd_decode_reuse(w->decoder, output, BLOCK_SIZE, input, size,
        &decoded) == RZSTD_PROCESS_END && decoded == BLOCK_SIZE;
  give(r, &w->taken);
  return good;
}
static uint8_t *cache_data(xe_zar *r) {
  uint8_t *data = (uint8_t *)retro_atomic_load_acquire_ptr(&r->cache_data);
  if (data) return data;
  data = (uint8_t *)malloc(CACHE_COUNT * BLOCK_SIZE);
  if (!data || retro_atomic_cas_ptr(&r->cache_data, NULL, data)) return data;
  free(data);
  return (uint8_t *)retro_atomic_load_acquire_ptr(&r->cache_data);
}
/* Nonzero if the place has the block, and is held for reading then. Waits if
 * another thread is filling it. */
static int cache_hold(xe_zar *r, unsigned slot, uint64_t block) {
  for (;;) {
    const int64_t state = retro_atomic_load_acquire_64(&r->states[slot]);
    if ((uint64_t)state >> 16 != block + 1) return 0;
    if (state & FILLING) {
      const int key = retro_eventcount_prepare_wait(&r->changed);
      if (retro_atomic_load_acquire_64(&r->states[slot]) == state)
        retro_eventcount_commit_wait(&r->changed, key);
      else
        retro_eventcount_cancel_wait(&r->changed);
    } else if (retro_atomic_cas_64(&r->states[slot], state, state + 1)) {
      const int now = retro_atomic_load_acquire_int(&r->clock);
      if (retro_atomic_load_acquire_int(&r->used[slot]) != now)
        retro_atomic_store_release_int(&r->used[slot], now);
      return 1;
    }
  }
}
/* The place that has it, held, or CACHE_COUNT without one. */
static unsigned cache_find(xe_zar *r, uint64_t block) {
  unsigned slot = (unsigned)retro_atomic_load_acquire_int(&r->hints[block % HINTS]);
  if (cache_hold(r, slot, block)) return slot;
  for (slot = 0; slot < CACHE_COUNT; ++slot)
    if (cache_hold(r, slot, block)) break;
  return slot;
}
static void cache_release(xe_zar *r, unsigned slot) {
  const int64_t had = retro_atomic_fetch_sub_64(&r->states[slot], 1);
  if (had & WANTED) retro_eventcount_notify(&r->changed);
}
/* The place that was not used for the longest, to be filled with the block. */
static unsigned cache_claim(xe_zar *r, uint64_t block) {
  const int64_t filling = (int64_t)((block + 1) << 16 | FILLING);
  int waits = 0;
  for (;;) {
    int key = 0;
    unsigned now, i, slot = CACHE_COUNT, age = 0;
    int64_t state = 0;
    if (waits) key = retro_eventcount_prepare_wait(&r->changed);
    now = (unsigned)retro_atomic_load_acquire_int(&r->clock);
    for (i = 0; i < CACHE_COUNT; ++i) {
      int64_t has = retro_atomic_load_acquire_64(&r->states[i]);
      unsigned since = now - (unsigned)retro_atomic_load_acquire_int(&r->used[i]);
      /* Who reads there then says when he is through. */
      while (waits && (has & READERS) && !(has & (WANTED | FILLING)) &&
          !retro_atomic_cas_64(&r->states[i], has, has | WANTED))
        has = retro_atomic_load_acquire_64(&r->states[i]);
      if (has & (FILLING | READERS)) continue;
      if (!has) since = 0x7fffffffU;
      /* Used just now, after the clock was read. */
      if (since > 0x7fffffffU) since = 0;
      if (slot == CACHE_COUNT || since > age) { slot = i; state = has; age = since; }
    }
    if (slot == CACHE_COUNT) {
      if (waits) retro_eventcount_commit_wait(&r->changed, key);
      waits = 1;
      continue;
    }
    if (waits) retro_eventcount_cancel_wait(&r->changed);
    if (!retro_atomic_cas_64(&r->states[slot], state, filling)) continue;
    retro_atomic_store_release_int(&r->used[slot], retro_atomic_fetch_add_int(&r->clock, 1) + 1);
    retro_atomic_store_release_int(&r->hints[block % HINTS], (int)slot);
    return slot;
  }
}
/* @size bytes from @within the block. */
static int block_copy(xe_zar *r, uint64_t block, size_t within, size_t size, uint8_t *out) {
  const uint8_t *view;
  uint8_t *data;
  uint64_t offset;
  size_t stored;
  unsigned slot;
  int good;
  slot = cache_find(r, block);
  if (slot != CACHE_COUNT) {
    data = (uint8_t *)retro_atomic_load_acquire_ptr(&r->cache_data);
    memcpy(out, data + slot * BLOCK_SIZE + within, size);
    cache_release(r, slot);
    return 1;
  }
  if (!block_location(r, block, &offset, &stored)) return 0;
  if (stored == BLOCK_SIZE && (view = xe_file_view(r->file, offset, stored)) != NULL) {
    memcpy(out, view + within, size);
    return 1;
  }
  /* All of it goes where it is wanted, and is not likely to be again. */
  if (size == BLOCK_SIZE) return block_decode(r, offset, stored, out);
  data = cache_data(r);
  if (!data) return 0;
  slot = cache_claim(r, block);
  data += slot * BLOCK_SIZE;
  good = block_decode(r, offset, stored, data);
  /* Only complete blocks, whose checksum is right, are seen in the cache. */
  if (good) memcpy(out, data + within, size);
  retro_atomic_store_release_64(&r->states[slot], good ? (int64_t)((block + 1) << 16) : 0);
  retro_eventcount_notify(&r->changed);
  return good;
}
const uint8_t *xe_zar_view(const xe_zar *r, uint32_t node,
    uint64_t offset, size_t length) {
  uint64_t size;
  if (!length || xe_zar_type(r, node) != 1) return NULL;
  size = xe_zar_size(r, node);
  if (offset > size || length > size - offset) return NULL;
  return raw_range(r, node_offset(node_ptr(r, node)) + offset, length);
}
uint64_t xe_zar_read(xe_zar *r, uint32_t node, uint64_t offset, uint64_t length, void *output) {
  uint64_t size, position, remaining, count;
  size_t within, step;
  uint8_t *out = (uint8_t *)output;
  const uint8_t *block;
  if (xe_zar_type(r, node) != 1) return 0;
  size = xe_zar_size(r, node);
  if (offset >= size) return 0;
  count = size - offset;
  if (count > length) count = length;
  if (count > (size_t)-1 || (!output && count)) return 0;
  if (!count) return 0;
  position = node_offset(node_ptr(r, node)) + offset;
  if (r->mapping) {
    uint64_t index = position / BLOCK_SIZE;
    const uint8_t *tag = r->sections[1].data + (size_t)(index / 16) * 40 +
        8 + (size_t)(index % 16) * 2;
    uint16_t encoded;
    /* The validated file extent bounds this tag. An all-ones length is
     * endian-independent; avoid calling the raw probe on compressed hits. */
    memcpy(&encoded, tag, sizeof(encoded));
    if (encoded == 0xffff) {
      block = raw_range(r, position, count);
      if (block) { memcpy(out, block, (size_t)count); return count; }
    }
  }
  for (remaining = count; remaining; remaining -= step) {
    within = (size_t)(position % BLOCK_SIZE);
    step = BLOCK_SIZE - within;
    if (step > remaining) step = (size_t)remaining;
    if (!block_copy(r, position / BLOCK_SIZE, within, step, out)) return 0;
    out += step; position += step;
  }
  return count;
}
#ifdef XE_ZAR_TEST
size_t xe_zar_test_cache_bytes(const xe_zar *r) {
  return retro_atomic_load_acquire_ptr(&r->cache_data) ? CACHE_COUNT * BLOCK_SIZE : 0;
}
int xe_zar_test_cached(const xe_zar *r, uint64_t block) {
  unsigned i;
  for (i = 0; i < CACHE_COUNT; ++i)
    if ((uint64_t)retro_atomic_load_acquire_64(&r->states[i]) >> 16 == block + 1) return 1;
  return 0;
}
size_t xe_zar_test_metadata_bytes(const xe_zar *r) {
  size_t result = 0;
  unsigned i;
  for (i = 1; i < 4; ++i) if (r->sections[i].owned) result += (size_t)r->sections[i].size;
  return result;
}
#endif
