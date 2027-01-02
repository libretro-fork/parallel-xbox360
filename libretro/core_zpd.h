/* The guest's occlusion reports (EVENT_WRITE_ZPD).
 *
 * The console has one set of sample counters that run on and on. The event
 * writes them to memory, and the Direct3D library in the title takes one
 * report from another. It has two ways to ask, and some titles use both: a
 * query brackets draws with two events, and a query batch writes one report
 * for each step, so that N intervals have N + 1 reports. So every stretch
 * between two events is measured here, bracketed or not.
 *
 * A report has four counters: samples that failed the depth test, passed it
 * or failed the stencil test, and all of them. Each is in two halves that the
 * library adds up. What the halves mean is not known, but 425307EC keeps only
 * 24 bits of each before it does, so they are kept even. Host GPUs count only
 * passed samples; the others take counting in the shaders
 * (occlusion_query_full_counters).
 *
 * Reports are owed in the order of the events. In the strict mode each is
 * written when the host has its answer. In the others a guess is written at
 * once, the last answer for the same address, and put right later.
 *
 * One thread, the GPU's, uses all of it. The queue has a fixed size, nothing
 * is allocated. */
#ifndef XE_CORE_ZPD_H
#define XE_CORE_ZPD_H

#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

/* The words of a counter slot the shaders write, one slot for each of the
 * host's queries. */
#define XE_ZPD_SLOT_TOTAL 0
#define XE_ZPD_SLOT_Z_FAIL 1
#define XE_ZPD_SLOT_Z_PASS 2
#define XE_ZPD_SLOT_STENCIL_FAIL 3
#define XE_ZPD_SLOT_WORDS 4
#define XE_ZPD_SLOT_BYTES (XE_ZPD_SLOT_WORDS * 4)

/* Reports owed at a time, a power of two. The host has 8192 queries, and
 * titles seen have a few dozen reports in a frame. */
#define XE_ZPD_REPORTS 4096
/* Addresses the last answer is kept for, and the slots they are found in, a
 * power of two. A title uses a small set over and over. */
#define XE_ZPD_GUESSES 1024
#define XE_ZPD_GUESS_SLOTS 2048

typedef struct xe_zpd_counts {
  uint64_t z_fail;
  uint64_t z_pass;
  uint64_t stencil_fail;
} xe_zpd_counts;

typedef struct xe_zpd_report {
  uint64_t handle; /* 0 for none; one more for each */
  uint64_t last_submission; /* with the end of its last segment */
  xe_zpd_counts delta;
  xe_zpd_counts guess;       /* for delta */
  xe_zpd_counts written;     /* what the title was given, by the guess */
  uint32_t address;
  uint32_t segments; /* closed ones the host has not answered */
  bool awaited;      /* the title polls it: only then worth a wait */
} xe_zpd_report;

/* To the title's memory. */
typedef void (*xe_zpd_write_t)(void *user, uint32_t address,
    const xe_zpd_counts *counts);

typedef struct xe_zpd {
  xe_zpd_report reports[XE_ZPD_REPORTS];
  uint32_t first; /* counts on past the size */
  uint32_t count;
  xe_zpd_report current; /* what is measured now, for the next event */
  uint64_t next_handle;
  uint32_t awaited;
  bool strict;
  bool keep_none; /* guess "no samples" if that was the last answer */
  /* The counters as of the last report written for good, and of the last
   * one there is. */
  xe_zpd_counts counter;
  xe_zpd_counts guessed;
  uint64_t stuck_since_ms; /* 0 for not */
  uint32_t guesses;
  uint32_t guess_address[XE_ZPD_GUESS_SLOTS]; /* 0 for free */
  xe_zpd_counts guess[XE_ZPD_GUESS_SLOTS];
  xe_zpd_write_t write;
  void *user;
} xe_zpd;

static INLINE xe_zpd_counts xe_zpd_passed(uint64_t samples) {
  xe_zpd_counts counts;
  counts.z_fail = 0;
  counts.z_pass = samples;
  counts.stencil_fail = 0;
  return counts;
}

/* The host's count and that of all samples before the tests. What did not
 * pass is put down to depth: the host cannot tell it from stencil. */
static INLINE xe_zpd_counts xe_zpd_passed_of(uint64_t samples,
    uint64_t total) {
  xe_zpd_counts counts = xe_zpd_passed(samples);
  if (total > samples) counts.z_fail = total - samples;
  return counts;
}

static INLINE xe_zpd_counts xe_zpd_slot(const uint32_t *slot) {
  xe_zpd_counts counts;
  counts.z_fail = slot[XE_ZPD_SLOT_Z_FAIL];
  counts.z_pass = slot[XE_ZPD_SLOT_Z_PASS];
  counts.stencil_fail = slot[XE_ZPD_SLOT_STENCIL_FAIL];
  return counts;
}

static INLINE void xe_zpd_add(xe_zpd_counts *to, const xe_zpd_counts *counts) {
  to->z_fail += counts->z_fail;
  to->z_pass += counts->z_pass;
  to->stencil_fail += counts->stencil_fail;
}

static INLINE bool xe_zpd_same(const xe_zpd_counts *a,
    const xe_zpd_counts *b) {
  return a->z_fail == b->z_fail && a->z_pass == b->z_pass &&
         a->stencil_fail == b->stencil_fail;
}

/* Host samples to the guest's, to the nearest, but never to none. */
static INLINE uint64_t xe_zpd_scale(uint64_t samples, uint32_t area) {
  if (area <= 1 || !samples) return samples;
  samples = (samples + (area >> 1)) / area;
  return samples ? samples : 1;
}

static INLINE xe_zpd_counts xe_zpd_guest(const xe_zpd_counts *host,
    uint32_t area) {
  xe_zpd_counts counts;
  counts.z_fail = xe_zpd_scale(host->z_fail, area);
  counts.z_pass = xe_zpd_scale(host->z_pass, area);
  counts.stencil_fail = xe_zpd_scale(host->stencil_fail, area);
  return counts;
}

/* The halves of a counter. The console's have 32 bits and wrap. */
static INLINE uint32_t xe_zpd_half_a(uint64_t count) {
  return (uint32_t)count - ((uint32_t)count >> 1);
}
static INLINE uint32_t xe_zpd_half_b(uint64_t count) {
  return (uint32_t)count >> 1;
}

/* Nothing is measured until the first event. */
static INLINE void xe_zpd_reset(xe_zpd *zpd, bool strict, bool keep_none,
    xe_zpd_write_t write, void *user) {
  memset(zpd, 0, sizeof(*zpd));
  zpd->next_handle = 1;
  zpd->strict = strict;
  zpd->keep_none = keep_none;
  zpd->write = write;
  zpd->user = user;
}

static INLINE xe_zpd_report *xe_zpd_at(xe_zpd *zpd, uint32_t index) {
  return &zpd->reports[(zpd->first + index) & (XE_ZPD_REPORTS - 1)];
}

/* Queued or current; null once it is written for good. */
static INLINE xe_zpd_report *xe_zpd_find(xe_zpd *zpd, uint64_t handle) {
  uint64_t front;
  if (!handle) return NULL;
  if (zpd->current.handle == handle) return &zpd->current;
  if (!zpd->count) return NULL;
  front = xe_zpd_at(zpd, 0)->handle;
  if (handle < front || handle - front >= zpd->count) return NULL;
  return xe_zpd_at(zpd, (uint32_t)(handle - front));
}

/* The slot of an address, or the free one it would take. */
static INLINE uint32_t xe_zpd_guess_slot(const xe_zpd *zpd,
    uint32_t address) {
  /* Reports are 32 bytes. */
  uint32_t slot = ((address >> 5) ^ (address >> 16)) & (XE_ZPD_GUESS_SLOTS - 1);
  while (zpd->guess_address[slot] && zpd->guess_address[slot] != address)
    slot = (slot + 1) & (XE_ZPD_GUESS_SLOTS - 1);
  return slot;
}

static INLINE void xe_zpd_remember(xe_zpd *zpd, uint32_t address,
    const xe_zpd_counts *delta) {
  uint32_t slot = xe_zpd_guess_slot(zpd, address);
  if (!zpd->guess_address[slot]) {
    /* They are only guesses: start over. */
    if (zpd->guesses >= XE_ZPD_GUESSES) {
      memset(zpd->guess_address, 0, sizeof(zpd->guess_address));
      zpd->guesses = 0;
      slot = xe_zpd_guess_slot(zpd, address);
    }
    zpd->guess_address[slot] = address;
    ++zpd->guesses;
  }
  zpd->guess[slot] = *delta;
}

/* Without an answer the front report has what came back so far, and at least
 * a sample, so that nothing flashes out of sight. */
static INLINE void xe_zpd_give_up(xe_zpd *zpd) {
  xe_zpd_report *front;
  if (!zpd->count) return;
  front = xe_zpd_at(zpd, 0);
  if (!front->delta.z_pass) front->delta.z_pass = 1;
  front->segments = 0;
}

/* A draw was left out of what is measured now: as if a sample of it passed,
 * for the same reason. */
static INLINE void xe_zpd_missed(xe_zpd *zpd) {
  if (!zpd->current.delta.z_pass) zpd->current.delta.z_pass = 1;
}

/* Writes the front report for good. True if the title had a wrong guess. */
static INLINE bool xe_zpd_retire_front(xe_zpd *zpd) {
  xe_zpd_report *front = xe_zpd_at(zpd, 0);
  bool wrong = false;
  zpd->stuck_since_ms = 0;
  xe_zpd_add(&zpd->counter, &front->delta);
  if (!zpd->strict) {
    xe_zpd_remember(zpd, front->address, &front->delta);
    wrong = !xe_zpd_same(&front->written, &zpd->counter);
  }
  if (zpd->strict || wrong)
    zpd->write(zpd->user, front->address, &zpd->counter);
  if (front->awaited) --zpd->awaited;
  ++zpd->first;
  --zpd->count;
  return wrong;
}

/* Puts the reports after a wrong guess right as far as is known. */
static INLINE void xe_zpd_rebase(xe_zpd *zpd) {
  xe_zpd_counts running = zpd->counter;
  uint32_t i;
  for (i = 0; i < zpd->count; ++i) {
    xe_zpd_report *report = xe_zpd_at(zpd, i);
    xe_zpd_add(&running, &report->guess);
    if (xe_zpd_same(&report->written, &running)) continue;
    zpd->write(zpd->user, report->address, &running);
    report->written = running;
  }
  zpd->guessed = running;
}

/* Writes what the host has answered, in order. Outside the strict mode one
 * that takes longer than @patience_ms is given up; it would hold up all
 * after it. @now_ms is not 0. */
static INLINE void xe_zpd_retire(xe_zpd *zpd, uint64_t now_ms,
    uint32_t patience_ms) {
  bool wrong = false;
  while (zpd->count) {
    if (xe_zpd_at(zpd, 0)->segments) {
      if (zpd->strict) break;
      if (!zpd->stuck_since_ms) zpd->stuck_since_ms = now_ms;
      if (now_ms - zpd->stuck_since_ms < patience_ms) break;
      xe_zpd_give_up(zpd);
    }
    if (xe_zpd_retire_front(zpd)) wrong = true;
  }
  if (wrong)
    xe_zpd_rebase(zpd);
  else if (!zpd->count)
    zpd->guessed = zpd->counter;
}

/* An event: ends what is measured, owes the title a report of it at
 * @address (not 0), and starts to measure for the next. */
static INLINE void xe_zpd_event(xe_zpd *zpd, uint32_t address, bool awaited) {
  xe_zpd_report *report = &zpd->current;
  if (zpd->count == XE_ZPD_REPORTS) {
    xe_zpd_give_up(zpd);
    if (xe_zpd_retire_front(zpd)) xe_zpd_rebase(zpd);
  }
  report->address = address;
  report->awaited = awaited;
  if (!zpd->strict) {
    uint32_t slot = xe_zpd_guess_slot(zpd, address);
    if (zpd->guess_address[slot] &&
        (zpd->guess[slot].z_pass || zpd->keep_none))
      report->guess = zpd->guess[slot];
    else
      report->guess = xe_zpd_passed(1);
    xe_zpd_add(&zpd->guessed, &report->guess);
    report->written = zpd->guessed;
    zpd->write(zpd->user, address, &report->written);
  }
  if (awaited) ++zpd->awaited;
  /* The first event has nothing before it. */
  if (!report->handle) report->handle = zpd->next_handle++;
  ++zpd->count;
  *xe_zpd_at(zpd, zpd->count - 1) = *report;
  memset(report, 0, sizeof(*report));
  report->handle = zpd->next_handle++;
}

/* The host's answer for a segment of a report, in host samples of a draw
 * scale of @area. */
static INLINE void xe_zpd_answer(xe_zpd *zpd, uint64_t handle,
    const xe_zpd_counts *host, uint32_t area) {
  xe_zpd_report *report = xe_zpd_find(zpd, handle);
  xe_zpd_counts guest;
  if (!report) return;
  if (report->segments) --report->segments;
  guest = xe_zpd_guest(host, area);
  xe_zpd_add(&report->delta, &guest);
}

/* The report whose answer brings the title the first one it polls: that one,
 * or the front one if it has all but may not be written yet. Null if there is
 * nothing to wait for. */
static INLINE const xe_zpd_report *xe_zpd_blocking(xe_zpd *zpd) {
  uint32_t i;
  if (!zpd->awaited) return NULL;
  for (i = 0; i < zpd->count; ++i) {
    const xe_zpd_report *report = xe_zpd_at(zpd, i);
    if (!report->awaited) continue;
    if (!report->segments) report = xe_zpd_at(zpd, 0);
    return report->segments ? report : NULL;
  }
  return NULL;
}

/* The fake mode: a count of samples of its own for each event. */
static INLINE void xe_zpd_fake(xe_zpd *zpd, uint32_t address,
    uint32_t samples) {
  const xe_zpd_counts counts = xe_zpd_passed(samples);
  xe_zpd_add(&zpd->guessed, &counts);
  zpd->counter = zpd->guessed;
  zpd->write(zpd->user, address, &zpd->counter);
}

#endif
