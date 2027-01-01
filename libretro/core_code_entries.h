/* What is known of the guest's functions by their addresses: which are being
 * compiled and which are ready, and those that lie in a range. An entry stays
 * where it is until the end, also once it is taken out, for code that runs may
 * still refer to it. What changes them is for one thread at a time. An address
 * is looked up by any thread meanwhile: one that is there may be missed while
 * they are changed, and who misses it looks again as one that changes them. */
#ifndef XE_CORE_CODE_ENTRIES_H
#define XE_CORE_CODE_ENTRIES_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_atomic.h>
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
  void *function;
  retro_atomic_int_t status; /* the user's. It tells that the above is there. */
  retro_atomic_ptr_t next;   /* in the chain of its hash */
  struct xe_code_entry *next_ready; /* in its page, by address */
} xe_code_entry;

typedef struct xe_code_entry_block {
  struct xe_code_entry_block *next;
  uint32_t used;
  xe_code_entry entries[XE_CODE_ENTRY_BLOCK];
} xe_code_entry_block;

/* A power of two of them. Those that became too few stay until the end, for who
 * still looks there: it leads to where the entries are now, or to nothing. */
typedef struct xe_code_chains {
  struct xe_code_chains *older;
  uint32_t count;
  retro_atomic_ptr_t heads[1];
} xe_code_chains;

/* Zeroes are an empty one. */
typedef struct xe_code_entries {
  retro_atomic_ptr_t chains;
  uint32_t count;
  uint32_t longest; /* of the ready ones, from the first instruction */
  xe_code_entry_block *blocks;
  xe_code_entry **leaves[XE_CODE_LEAVES];
} xe_code_entries;

static INLINE uint32_t xe_code_entry_hash_(uint32_t address) {
  address = (address >> 2) * 0x9E3779B1u;
  return address ^ (address >> 15);
}

static INLINE xe_code_entry *xe_code_entry_at_(const retro_atomic_ptr_t *at) {
  return (xe_code_entry *)retro_atomic_load_acquire_ptr(at);
}

static INLINE xe_code_chains *xe_code_entry_chains_(
    const xe_code_entries *entries) {
  return (xe_code_chains *)retro_atomic_load_acquire_ptr(&entries->chains);
}

static INLINE retro_atomic_ptr_t *xe_code_entry_head_(xe_code_chains *chains,
    uint32_t address) {
  return &chains->heads[xe_code_entry_hash_(address) & (chains->count - 1)];
}

/* For any thread. */
static INLINE xe_code_entry *xe_code_entry_find(const xe_code_entries *entries,
    uint32_t address) {
  xe_code_chains *chains = xe_code_entry_chains_(entries);
  xe_code_entry *entry;
  if (!chains) return NULL;
  entry = xe_code_entry_at_(xe_code_entry_head_(chains, address));
  while (entry && entry->address != address)
    entry = xe_code_entry_at_(&entry->next);
  return entry;
}

static INLINE void xe_code_entry_chain_(xe_code_chains *chains,
    xe_code_entry *entry) {
  retro_atomic_ptr_t *head = xe_code_entry_head_(chains, entry->address);
  retro_atomic_store_release_ptr(&entry->next, xe_code_entry_at_(head));
  retro_atomic_store_release_ptr(head, entry);
}

/* For an address there is none for: zeroes but for it. Null without memory. */
static INLINE xe_code_entry *xe_code_entry_add(xe_code_entries *entries,
    uint32_t address) {
  xe_code_chains *chains = xe_code_entry_chains_(entries);
  xe_code_entry *entry;
  if (!chains || entries->count >= chains->count) {
    const uint32_t count = chains ? chains->count * 2
                                  : XE_CODE_ENTRY_FIRST_CHAINS;
    xe_code_chains *more = (xe_code_chains *)calloc(1, sizeof(*more) +
        (count - 1) * sizeof(more->heads[0]));
    /* Without it the chains there are only grow longer. */
    if (more) {
      uint32_t i;
      more->older = chains;
      more->count = count;
      for (i = 0; chains && i < chains->count; ++i) {
        entry = xe_code_entry_at_(&chains->heads[i]);
        while (entry) {
          xe_code_entry *next = xe_code_entry_at_(&entry->next);
          xe_code_entry_chain_(more, entry);
          entry = next;
        }
      }
      retro_atomic_store_release_ptr(&entries->chains, more);
      chains = more;
    } else if (!chains) {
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
  xe_code_entry_chain_(chains, entry);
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
  retro_atomic_ptr_t *at = xe_code_entry_head_(
      xe_code_entry_chains_(entries), entry->address);
  while (xe_code_entry_at_(at) != entry) at = &xe_code_entry_at_(at)->next;
  /* Its own stays, for who is there. */
  retro_atomic_store_release_ptr(at, xe_code_entry_at_(&entry->next));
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
  xe_code_chains *chains = xe_code_entry_chains_(entries);
  uint32_t i;
  while (entries->blocks) {
    xe_code_entry_block *next = entries->blocks->next;
    free(entries->blocks);
    entries->blocks = next;
  }
  for (i = 0; i < XE_CODE_LEAVES; ++i) free(entries->leaves[i]);
  while (chains) {
    xe_code_chains *older = chains->older;
    free(chains);
    chains = older;
  }
  memset(entries, 0, sizeof(*entries));
}

#endif
