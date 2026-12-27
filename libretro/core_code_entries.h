/* What is known of the guest's functions by their addresses: which are being
 * compiled and which are ready, and those that lie in a range. An entry stays
 * where it is until the end, also once it is taken out, for code that runs may
 * still refer to it. No locking. */
#ifndef XE_CORE_CODE_ENTRIES_H
#define XE_CORE_CODE_ENTRIES_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_CODE_ENTRY_BLOCK 256
#define XE_CODE_ENTRY_FIRST_CHAINS 1024u

/* A leaf is 4 MB of the guest's addresses, a page of it 4 KB. */
#define XE_CODE_LEAVES 1024
#define XE_CODE_LEAF_PAGES 1024

typedef struct xe_code_entry {
  uint32_t address;
  uint32_t end_address; /* of its last instruction */
  int status;           /* the user's */
  void *function;
  struct xe_code_entry *next;       /* in the chain of its hash */
  struct xe_code_entry *next_ready; /* in its page, by address */
} xe_code_entry;

typedef struct xe_code_entry_block {
  struct xe_code_entry_block *next;
  uint32_t used;
  xe_code_entry entries[XE_CODE_ENTRY_BLOCK];
} xe_code_entry_block;

/* Zeroes are an empty one. */
typedef struct xe_code_entries {
  xe_code_entry **chains;
  uint32_t chain_count; /* a power of two, or 0 */
  uint32_t count;
  uint32_t longest; /* of the ready ones, from the first instruction */
  xe_code_entry_block *blocks;
  xe_code_entry **leaves[XE_CODE_LEAVES];
} xe_code_entries;

static INLINE uint32_t xe_code_entry_hash_(uint32_t address) {
  address = (address >> 2) * 0x9E3779B1u;
  return address ^ (address >> 15);
}

static INLINE xe_code_entry *xe_code_entry_find(const xe_code_entries *entries,
    uint32_t address) {
  xe_code_entry *entry;
  if (!entries->chain_count) return NULL;
  entry = entries->chains[xe_code_entry_hash_(address) &
      (entries->chain_count - 1)];
  while (entry && entry->address != address) entry = entry->next;
  return entry;
}

/* For an address there is none for: zeroes but for it. Null without memory. */
static INLINE xe_code_entry *xe_code_entry_add(xe_code_entries *entries,
    uint32_t address) {
  xe_code_entry *entry;
  xe_code_entry **chain;
  if (entries->count >= entries->chain_count) {
    const uint32_t chain_count = entries->chain_count
        ? entries->chain_count * 2 : XE_CODE_ENTRY_FIRST_CHAINS;
    xe_code_entry **chains =
        (xe_code_entry **)calloc(chain_count, sizeof(*chains));
    /* Without it the chains there are only grow longer. */
    if (chains) {
      uint32_t i;
      for (i = 0; i < entries->chain_count; ++i) {
        while ((entry = entries->chains[i]) != NULL) {
          entries->chains[i] = entry->next;
          chain = &chains[xe_code_entry_hash_(entry->address) &
              (chain_count - 1)];
          entry->next = *chain;
          *chain = entry;
        }
      }
      free(entries->chains);
      entries->chains = chains;
      entries->chain_count = chain_count;
    } else if (!entries->chain_count) {
      return NULL;
    }
  }
  if (!entries->blocks || entries->blocks->used == XE_CODE_ENTRY_BLOCK) {
    xe_code_entry_block *block =
        (xe_code_entry_block *)calloc(1, sizeof(*block));
    if (!block) return NULL;
    block->next = entries->blocks;
    entries->blocks = block;
  }
  entry = &entries->blocks->entries[entries->blocks->used++];
  entry->address = address;
  chain = &entries->chains[xe_code_entry_hash_(address) &
      (entries->chain_count - 1)];
  entry->next = *chain;
  *chain = entry;
  ++entries->count;
  return entry;
}

/* Where the ready ones of a page begin, or null if there is no such place. */
static INLINE xe_code_entry **xe_code_entry_page_(
    const xe_code_entries *entries, uint32_t address) {
  xe_code_entry **leaf = entries->leaves[address >> 22];
  return leaf ? &leaf[(address >> 12) & (XE_CODE_LEAF_PAGES - 1)] : NULL;
}

/* It is found by range from now on, if it was not taken out. False without
 * memory for that. */
static INLINE bool xe_code_entry_ready(xe_code_entries *entries,
    xe_code_entry *entry, uint32_t end_address) {
  xe_code_entry **at;
  entry->end_address = end_address;
  if (xe_code_entry_find(entries, entry->address) != entry) return true;
  if (!entries->leaves[entry->address >> 22]) {
    entries->leaves[entry->address >> 22] = (xe_code_entry **)calloc(
        XE_CODE_LEAF_PAGES, sizeof(xe_code_entry *));
    if (!entries->leaves[entry->address >> 22]) return false;
  }
  if (end_address > entry->address &&
      end_address - entry->address > entries->longest)
    entries->longest = end_address - entry->address;
  at = xe_code_entry_page_(entries, entry->address);
  while (*at && (*at)->address < entry->address) at = &(*at)->next_ready;
  if (*at == entry) return true;
  entry->next_ready = *at;
  *at = entry;
  return true;
}

static INLINE void xe_code_entry_unchain_(xe_code_entries *entries,
    xe_code_entry *entry) {
  xe_code_entry **at = &entries->chains[xe_code_entry_hash_(entry->address) &
      (entries->chain_count - 1)];
  while (*at != entry) at = &(*at)->next;
  *at = entry->next;
  entry->next = NULL;
  --entries->count;
}

static INLINE void xe_code_entry_remove(xe_code_entries *entries,
    uint32_t address) {
  xe_code_entry *entry = xe_code_entry_find(entries, address);
  xe_code_entry **at;
  if (!entry) return;
  xe_code_entry_unchain_(entries, entry);
  at = xe_code_entry_page_(entries, address);
  while (at && *at && *at != entry) at = &(*at)->next_ready;
  if (at && *at) {
    *at = entry->next_ready;
    entry->next_ready = NULL;
  }
}

/* Calls @visit, by address, with each ready one that has an instruction in
 * @start to @end, both included, after taking it out if @take. It must not
 * change what is here. */
static INLINE void xe_code_entries_in(xe_code_entries *entries,
    uint32_t start, uint32_t end, bool take,
    void (*visit)(void *context, xe_code_entry *entry), void *context) {
  /* None that starts further below reaches the range. */
  const uint32_t lowest =
      start > entries->longest ? start - entries->longest : 0;
  uint32_t page = lowest >> 12;
  const uint32_t last_page = end >> 12;
  if (end < start) return;
  while (page <= last_page) {
    xe_code_entry **at = xe_code_entry_page_(entries, page << 12);
    if (!at) {
      page = (page | (XE_CODE_LEAF_PAGES - 1)) + 1;
      continue;
    }
    while (*at && (*at)->address <= end) {
      xe_code_entry *entry = *at;
      if (entry->address < lowest || entry->end_address < start) {
        at = &entry->next_ready;
        continue;
      }
      if (take) {
        *at = entry->next_ready;
        entry->next_ready = NULL;
        xe_code_entry_unchain_(entries, entry);
      } else {
        at = &entry->next_ready;
      }
      visit(context, entry);
    }
    ++page;
  }
}

static INLINE void xe_code_entries_free(xe_code_entries *entries) {
  uint32_t i;
  while (entries->blocks) {
    xe_code_entry_block *next = entries->blocks->next;
    free(entries->blocks);
    entries->blocks = next;
  }
  for (i = 0; i < XE_CODE_LEAVES; ++i) free(entries->leaves[i]);
  free(entries->chains);
  memset(entries, 0, sizeof(*entries));
}

#endif
