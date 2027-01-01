/* What a resolve wrote gets into guest RAM when somebody accesses it there, on
 * his own thread. The GPU thread says whose output is where and goes on. Those
 * who need the same pages wait for each other, and nobody else does. */
#ifndef XE_CORE_RESOLVE_PROVIDE_H
#define XE_CORE_RESOLVE_PROVIDE_H

#include "core_page_claims.h"
#include "core_resolve_owners.h"
#include "core_resolve_readback.h"
#include "core_resolve_rearm.h"

typedef struct xe_resolve_provider {
  xe_resolve_readback *pages; /* with XE_CLAIM_SLOTS slots */
  xe_resolve_owners *owners;
  xe_resolve_rearm *rearm;
  xe_page_claims *claims;
  void *context;
  int packed; /* as xe_resolve_snapshot_make has it */
  /* The last submission the GPU has, which goes up only. Who makes it go up
   * then has to begin with the rearms, with
   * retro_atomic_thread_fence_seq_cst() between the two. */
  uint64_t (*submitted)(void *context);
  /* Copies the ranges, and waits for it. Without any lock that somebody can
   * have who needs these pages. 0 if it cannot. */
  int (*copy)(void *context, uint64_t key, uint64_t submission,
      const xe_resolve_copy_plan *ranges, uint32_t slot);
} xe_resolve_provider;

/* A key is where the resolve wrote, and how much. */
static INLINE uint64_t xe_resolve_key(uint32_t address, uint32_t length) {
  return (uint64_t)address << 32 | length;
}

static INLINE int xe_resolve_uncopied(uint64_t state) {
  return (state & (XE_RESOLVE_COPYABLE | XE_RESOLVE_IN_RAM)) ==
      XE_RESOLVE_COPYABLE;
}

/* For an access to pages @from to @to. 0 if the GPU thread or another one got
 * further with it meanwhile, and it has to be looked at again. */
static INLINE int xe_resolve_provide_row(const xe_resolve_provider *p,
    xe_resolve_owner_state *row, uint64_t key, uint32_t from, uint32_t to,
    int write) {
  /* By the key, as the row can be another's by now. Its state shows that. */
  const uint32_t address = (uint32_t)(key >> 32), length = (uint32_t)key;
  const uint64_t state = xe_resolve_state_load(row);
  const uint64_t submission = xe_resolve_state_submission(state);
  int submitted;
  uint32_t first, last;
  if (!xe_resolve_uncopied(state) ||
      !xe_resolve_page_window(address, length, &first, &last)) return 1;
  submitted = submission <= p->submitted(p->context);
  if (submitted) {
    uint64_t now;
    int copied = 0, same;
    xe_page_claims_take(p->claims, first, last);
    now = xe_resolve_state_load(row);
    same = xe_resolve_uncopied(now) &&
        xe_resolve_state_submission(now) == submission;
    if (same) {
      const uint32_t slot = xe_page_claims_take_slot(p->claims);
      xe_resolve_copy_plan ranges;
      xe_resolve_snapshot_make_in(p->pages, slot, key, address, length,
          (now & XE_RESOLVE_CLIP_FIRST) != 0, (now & XE_RESOLVE_CLIP_LAST) != 0,
          p->packed, &ranges);
      /* If it was resolved again, the pages can be those of that one, which the
       * GPU does not have yet. A resolve has its state before its pages. */
      same = xe_resolve_state_submission(xe_resolve_state_load(row)) ==
          submission;
      if (same) copied = p->copy(p->context, key, submission, &ranges, slot);
      /* Not if it was resolved again: that is still to be copied. */
      if (copied) xe_resolve_state_add(row, now, XE_RESOLVE_IN_RAM);
      xe_page_claims_release_slot(p->claims, slot);
    }
    xe_page_claims_release(p->claims, first, last);
    if (!same) return 0;
    if (copied) return 1;
  }
  /* The access goes ahead of the copy. */
  if (write) {
    /* An edge page that it hits and that the resolve has a part of holds what
     * the CPU writes there, and not only what the GPU wrote. */
    uint32_t clip = 0;
    if ((address & 4095) && from <= first && to >= first)
      clip |= XE_RESOLVE_CLIP_FIRST;
    if (((address + length) & 4095) && from <= last && to >= last)
      clip |= XE_RESOLVE_CLIP_LAST;
    if (clip && !xe_resolve_state_add(row, state, clip)) return 0;
  }
  xe_resolve_rearm_mark(p->rearm, address, length);
  retro_atomic_thread_fence_seq_cst();
  /* If it was submitted since, its rearms may have been before the mark. */
  return submitted || submission > p->submitted(p->context);
}

/* Before an access to guest RAM, or one that the host makes. What is not
 * submitted yet stays as it is, and its watches are armed again once it is. */
static INLINE void xe_resolve_provide(const xe_resolve_provider *p,
    uint32_t address, uint32_t length, int write) {
  uint32_t first, last, page;
  uint64_t before = 0;
  if (!p->pages->owners ||
      !xe_resolve_page_window(address, length, &first, &last)) return;
  for (page = first; page <= last; ++page) {
    const uint64_t key = xe_resolve_owner_load(p->pages, page);
    xe_resolve_owner_state *row;
    if (!key || key == before) continue;
    before = key;
    row = xe_resolve_owners_find(p->owners, key);
    while (row && !xe_resolve_provide_row(p, row, key, first, last, write)) {}
  }
  /* A copy of what was here before may still be landing. */
  xe_page_claims_wait(p->claims, first, last);
}

/* Nothing that was written there is copied any more, nor still lands. */
static INLINE void xe_resolve_discard(const xe_resolve_provider *p,
    uint32_t address, uint32_t length) {
  uint32_t first, last;
  if (!p->pages->owners ||
      !xe_resolve_page_window(address, length, &first, &last)) return;
  xe_resolve_owner_set(p->pages, address, length, 0);
  xe_page_claims_wait(p->claims, first, last);
}

/* The CPU looks at these pages. */
static INLINE void xe_resolve_note_read(const xe_resolve_provider *p,
    uint32_t address, uint32_t length) {
  uint32_t first, last, page;
  uint64_t before = 0;
  if (!p->pages->owners ||
      !xe_resolve_page_window(address, length, &first, &last)) return;
  for (page = first; page <= last; ++page) {
    const uint64_t key = xe_resolve_owner_load(p->pages, page);
    xe_resolve_owner_state *row;
    if (!key || key == before) continue;
    before = key;
    row = xe_resolve_owners_find(p->owners, key);
    if (row)
      xe_resolve_state_add(row, xe_resolve_state_load(row), XE_RESOLVE_READ);
  }
}

/* The GPU thread's: @submission writes [@address, @address + @length). Nonzero
 * if the CPU read what the last one there wrote, and -1 without a place. Watch
 * the pages after this. */
static INLINE int xe_resolve_record(const xe_resolve_provider *p,
    uint32_t address, uint32_t length, uint64_t submission, uint32_t frame,
    int copyable) {
  const uint64_t key = xe_resolve_key(address, length);
  xe_resolve_owner_state *row;
  uint64_t before;
  if (p->owners->count >= XE_RESOLVE_OWNER_CAPACITY)
    xe_resolve_owners_prune(p->owners, p->pages, frame);
  row = xe_resolve_owners_get(p->owners, key);
  if (!row) return -1;
  row->address = address;
  row->length = length;
  row->frame = frame;
  before = xe_resolve_state_replace(row,
      xe_resolve_state_make(submission, copyable ? XE_RESOLVE_COPYABLE : 0));
  /* After its row, which is looked for by who finds it in a page. */
  xe_resolve_owner_set(p->pages, address, length, key);
  return (before & XE_RESOLVE_READ) != 0;
}

#endif
