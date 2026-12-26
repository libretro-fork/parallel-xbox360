/* The host's occlusion queries: which are free, whose answers are still to be
 * copied to where the CPU reads them, and which are on their way. Both
 * backends have as many queries as here, made once.
 *
 * Sets of queries are bits, so that runs of neighbours, which one command can
 * copy or clear, come out of them in order. One thread, the GPU's, uses all of
 * it, and nothing is allocated. MSVC C89. */
#ifndef XE_CORE_QUERY_SLOTS_H
#define XE_CORE_QUERY_SLOTS_H

#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#include "core_viz.h"

#define XE_QUERY_SLOTS 8192 /* a power of two */
#define XE_QUERY_WORDS (XE_QUERY_SLOTS / 32)
#define XE_QUERY_NONE 0xFFFFFFFFu

typedef struct xe_query_set {
  uint32_t bits[XE_QUERY_WORDS];
  uint32_t count;
} xe_query_set;

/* Neighbours in a set, from @start on; none is the end of it. */
typedef struct xe_query_run {
  uint32_t start;
  uint32_t count;
} xe_query_run;

/* An answer on its way. */
typedef struct xe_query_answer {
  uint64_t submission;
  uint64_t report; /* core_zpd.h's; 0 for none */
  xe_viz_handle viz;
  uint32_t slot;
  uint32_t use;
  uint32_t scale_area;
  bool counter; /* counted by the shaders, not the host */
  bool hybrid;  /* by both */
} xe_query_answer;

typedef struct xe_query_slots {
  xe_query_set unused;
  /* Counter slots with an earlier use's counts in them, in use or not. */
  xe_query_set stale;
  uint32_t unused_stale;
  uint32_t lowest; /* no word before it has one unused */
  /* Goes up when a query is taken and when it is given back, so an answer or
   * a return that is not of the use there is now is told apart. */
  uint32_t uses[XE_QUERY_SLOTS];
  xe_query_set copy_host;    /* answers to copy: the host's */
  xe_query_set copy_counter; /* and the shaders' */
  xe_query_answer answers[XE_QUERY_SLOTS]; /* in order of submission */
  uint32_t first;
  uint32_t count;
} xe_query_slots;

static INLINE uint32_t xe_query_low_bit(uint32_t bits) {
  uint32_t index = 0;
  if (!(bits & 0xFFFF)) { index += 16; bits >>= 16; }
  if (!(bits & 0xFF)) { index += 8; bits >>= 8; }
  if (!(bits & 0xF)) { index += 4; bits >>= 4; }
  if (!(bits & 3)) { index += 2; bits >>= 2; }
  return index + !(bits & 1);
}

static INLINE bool xe_query_has(const xe_query_set *set, uint32_t slot) {
  return (set->bits[slot >> 5] >> (slot & 31) & 1) != 0;
}

static INLINE void xe_query_put(xe_query_set *set, uint32_t slot) {
  const uint32_t bit = 1u << (slot & 31);
  if (set->bits[slot >> 5] & bit) return;
  set->bits[slot >> 5] |= bit;
  ++set->count;
}

static INLINE void xe_query_take(xe_query_set *set, uint32_t slot) {
  const uint32_t bit = 1u << (slot & 31);
  if (!(set->bits[slot >> 5] & bit)) return;
  set->bits[slot >> 5] &= ~bit;
  --set->count;
}

static INLINE void xe_query_clear(xe_query_set *set) {
  if (set->count) memset(set, 0, sizeof(*set));
}

/* The next run at @from or after, of those that are in @with too if it is
 * given. False at the end. */
static INLINE bool xe_query_next(const xe_query_set *set,
    const xe_query_set *with, uint32_t from, xe_query_run *run) {
  uint32_t word = from >> 5, bits, start, end;
  if (from >= XE_QUERY_SLOTS || !set->count) return false;
#define XE_QUERY_BITS(w) (set->bits[w] & (with ? with->bits[w] : 0xFFFFFFFFu))
  bits = XE_QUERY_BITS(word) & (0xFFFFFFFFu << (from & 31));
  while (!bits) {
    if (++word == XE_QUERY_WORDS) return false;
    bits = XE_QUERY_BITS(word);
  }
  start = word * 32 + xe_query_low_bit(bits);
  /* To the first one that is missing. */
  bits = ~XE_QUERY_BITS(word) & (0xFFFFFFFFu << (start & 31));
  while (!bits) {
    if (++word == XE_QUERY_WORDS) break;
    bits = ~XE_QUERY_BITS(word);
  }
#undef XE_QUERY_BITS
  end = word == XE_QUERY_WORDS ? XE_QUERY_SLOTS :
      word * 32 + xe_query_low_bit(bits);
  run->start = start;
  run->count = end - start;
  return true;
}

/* All unused. @counters is whether the shaders count, in memory with anything
 * in it. */
static INLINE void xe_query_slots_reset(xe_query_slots *slots, bool counters) {
  memset(slots, 0, sizeof(*slots));
  memset(slots->unused.bits, 0xFF, sizeof(slots->unused.bits));
  slots->unused.count = XE_QUERY_SLOTS;
  if (counters) {
    slots->stale = slots->unused;
    slots->unused_stale = XE_QUERY_SLOTS;
  }
}

/* A query for use, with a clean counter if there is one; or none. */
static INLINE uint32_t xe_query_acquire(xe_query_slots *slots, uint32_t *use) {
  const bool clean = slots->unused.count != slots->unused_stale;
  uint32_t word, bits = 0, slot;
  *use = 0;
  if (!slots->unused.count) return XE_QUERY_NONE;
  while (!slots->unused.bits[slots->lowest]) ++slots->lowest;
  for (word = slots->lowest; word < XE_QUERY_WORDS; ++word) {
    bits = slots->unused.bits[word];
    if (clean) bits &= ~slots->stale.bits[word];
    if (bits) break;
  }
  slot = word * 32 + xe_query_low_bit(bits);
  xe_query_take(&slots->unused, slot);
  if (!clean) --slots->unused_stale;
  *use = ++slots->uses[slot];
  return slot;
}

static INLINE bool xe_query_is(const xe_query_slots *slots, uint32_t slot,
    uint32_t use) {
  return slot < XE_QUERY_SLOTS && slots->uses[slot] == use;
}

/* False if the use is over already. @counted is whether the shaders may have
 * written the counter. */
static INLINE bool xe_query_release(xe_query_slots *slots, uint32_t slot,
    uint32_t use, bool counted) {
  if (!xe_query_is(slots, slot, use)) return false;
  ++slots->uses[slot];
  if (counted) xe_query_put(&slots->stale, slot);
  if (xe_query_has(&slots->stale, slot)) ++slots->unused_stale;
  xe_query_put(&slots->unused, slot);
  if (slot >> 5 < slots->lowest) slots->lowest = slot >> 5;
  return true;
}

/* The unused ones with counts in them, run by run, and then that all of those
 * were cleared. */
static INLINE bool xe_query_next_stale(const xe_query_slots *slots,
    uint32_t from, xe_query_run *run) {
  return slots->unused_stale &&
         xe_query_next(&slots->stale, &slots->unused, from, run);
}
static INLINE void xe_query_cleaned(xe_query_slots *slots) {
  uint32_t word;
  if (!slots->unused_stale) return;
  for (word = 0; word < XE_QUERY_WORDS; ++word)
    slots->stale.bits[word] &= ~slots->unused.bits[word];
  slots->stale.count -= slots->unused_stale;
  slots->unused_stale = 0;
}

/* Answers. Each has a query of its own, so there is room. */
static INLINE void xe_query_expect(xe_query_slots *slots,
    const xe_query_answer *answer) {
  slots->answers[(slots->first + slots->count) & (XE_QUERY_SLOTS - 1)] = *answer;
  ++slots->count;
}
/* The oldest, or null. */
static INLINE const xe_query_answer *xe_query_oldest(
    const xe_query_slots *slots) {
  return slots->count ? &slots->answers[slots->first & (XE_QUERY_SLOTS - 1)]
                      : NULL;
}
/* The oldest if it is of @completed or before: false if there is none. */
static INLINE bool xe_query_arrived(xe_query_slots *slots, uint64_t completed,
    xe_query_answer *answer) {
  const xe_query_answer *oldest = xe_query_oldest(slots);
  if (!oldest || oldest->submission > completed) return false;
  *answer = *oldest;
  ++slots->first;
  --slots->count;
  return true;
}

#endif
