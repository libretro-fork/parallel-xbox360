/* Pages of guest memory that a thread copies to. It claims them first, all it
 * may write, and two that have a page in common come one after the other. Who
 * needs other pages goes on. Nothing is claimed for what only looks. */
#ifndef XE_CORE_PAGE_CLAIMS_H
#define XE_CORE_PAGE_CLAIMS_H

#include <stdint.h>

#include <retro_atomic.h>
#include <retro_inline.h>
#include <rthreads/retro_eventcount.h>

#define XE_CLAIM_PAGES 0x20000u /* 512 MiB of 4 KiB */
#define XE_CLAIM_SLOTS 4u

typedef struct xe_page_claims {
  retro_atomic_int_t words[XE_CLAIM_PAGES / 32];
  retro_atomic_int_t slots; /* a bit for each that is taken */
  retro_eventcount_t released;
} xe_page_claims;

/* 0 without what it takes to wait. Free it if not. */
static INLINE int xe_page_claims_init(xe_page_claims *claims) {
  uint32_t i;
  for (i = 0; i < XE_CLAIM_PAGES / 32; ++i)
    retro_atomic_int_init(&claims->words[i], 0);
  retro_atomic_int_init(&claims->slots, 0);
  return retro_eventcount_init(&claims->released) != 0;
}

static INLINE void xe_page_claims_free(xe_page_claims *claims) {
  retro_eventcount_free(&claims->released);
}

static INLINE uint32_t xe_page_claims_mask(uint32_t word, uint32_t first,
    uint32_t last) {
  uint32_t mask = UINT32_MAX;
  if (word == first / 32) mask &= UINT32_MAX << (first % 32);
  if (word == last / 32) mask &= UINT32_MAX >> (31 - last % 32);
  return mask;
}

/* Until none of the bits is set in the word, which is returned. */
static INLINE uint32_t xe_page_claims_wait_word(xe_page_claims *claims,
    uint32_t word, uint32_t mask) {
  for (;;) {
    uint32_t now =
        (uint32_t)retro_atomic_load_acquire_int(&claims->words[word]);
    int key;
    if (!(now & mask)) return now;
    key = retro_eventcount_prepare_wait(&claims->released);
    now = (uint32_t)retro_atomic_load_acquire_int(&claims->words[word]);
    if (now & mask) retro_eventcount_commit_wait(&claims->released, key);
    else retro_eventcount_cancel_wait(&claims->released);
  }
}

/* Pages @first to @last. No other claim may be held: they are taken from the
 * lowest on, so that nobody waits for somebody who waits for him. What was
 * stored by who then looks with xe_page_claims_wait is seen after this. */
static INLINE void xe_page_claims_take(xe_page_claims *claims, uint32_t first,
    uint32_t last) {
  uint32_t word;
  for (word = first / 32; word <= last / 32; ++word) {
    const uint32_t mask = xe_page_claims_mask(word, first, last);
    uint32_t now;
    do now = xe_page_claims_wait_word(claims, word, mask);
    while (!retro_atomic_cas_int(&claims->words[word], (int)now,
        (int)(now | mask)));
  }
  retro_atomic_thread_fence_seq_cst();
}

static INLINE void xe_page_claims_release(xe_page_claims *claims,
    uint32_t first, uint32_t last) {
  uint32_t word;
  for (word = first / 32; word <= last / 32; ++word)
    retro_atomic_fetch_and_int(&claims->words[word],
        (int)~xe_page_claims_mask(word, first, last));
  retro_eventcount_notify(&claims->released);
}

/* Until the claims there were on any of these are over. */
static INLINE void xe_page_claims_wait(xe_page_claims *claims, uint32_t first,
    uint32_t last) {
  uint32_t word;
  retro_atomic_thread_fence_seq_cst();
  for (word = first / 32; word <= last / 32; ++word)
    xe_page_claims_wait_word(claims, word,
        xe_page_claims_mask(word, first, last));
}

/* One of what there are XE_CLAIM_SLOTS of, for as long as a copy takes. With
 * pages claimed, and not the other way round. */
static INLINE uint32_t xe_page_claims_take_slot(xe_page_claims *claims) {
  for (;;) {
    const uint32_t all = (1u << XE_CLAIM_SLOTS) - 1;
    uint32_t now = (uint32_t)retro_atomic_load_acquire_int(&claims->slots);
    uint32_t slot;
    int key;
    for (slot = 0; slot < XE_CLAIM_SLOTS; ++slot)
      if (!(now & (1u << slot))) break;
    if (slot < XE_CLAIM_SLOTS) {
      if (retro_atomic_cas_int(&claims->slots, (int)now,
          (int)(now | (1u << slot)))) return slot;
      continue;
    }
    key = retro_eventcount_prepare_wait(&claims->released);
    now = (uint32_t)retro_atomic_load_acquire_int(&claims->slots);
    if (now == all) retro_eventcount_commit_wait(&claims->released, key);
    else retro_eventcount_cancel_wait(&claims->released);
  }
}

static INLINE void xe_page_claims_release_slot(xe_page_claims *claims,
    uint32_t slot) {
  retro_atomic_fetch_and_int(&claims->slots, (int)~(1u << slot));
  retro_eventcount_notify(&claims->released);
}

#endif
