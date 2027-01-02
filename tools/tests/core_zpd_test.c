/* The guest's occlusion reports: what a title finds in memory, and when. */
#include "libretro/core_zpd.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define PATIENCE 250

static xe_zpd zpd;
static uint64_t memory[0x10000]; /* z_pass at address / 32 */
static unsigned writes;

static void put(void *user, uint32_t address, const xe_zpd_counts *counts) {
  CHECK(user == &zpd);
  memory[address / 32] = counts->z_pass;
  ++writes;
}
static uint64_t at(uint32_t address) { return memory[address / 32]; }

static void start(bool strict, bool keep_none) {
  xe_zpd_reset(&zpd, strict, keep_none, put, &zpd);
  memset(memory, 0, sizeof(memory));
  writes = 0;
}
/* A segment of what is measured now. */
static uint64_t segment(void) {
  ++zpd.current.segments;
  zpd.current.last_submission = zpd.current.handle;
  return zpd.current.handle;
}
static void answer(uint64_t handle, uint64_t samples) {
  const xe_zpd_counts counts = xe_zpd_passed(samples);
  xe_zpd_answer(&zpd, handle, &counts, 1);
}

static void test_counts(void) {
  static const uint32_t slot[XE_ZPD_SLOT_WORDS] = {60, 10, 20, 30};
  xe_zpd_counts counts = xe_zpd_slot(slot), scaled;
  CHECK(counts.z_fail == 10 && counts.z_pass == 20 && counts.stencil_fail == 30);
  counts = xe_zpd_passed_of(7, 10);
  CHECK(counts.z_pass == 7 && counts.z_fail == 3 && !counts.stencil_fail);
  CHECK(!xe_zpd_passed_of(7, 5).z_fail);
  counts = xe_zpd_passed_of(1, 11);
  scaled = xe_zpd_guest(&counts, 4);
  CHECK(scaled.z_pass == 1 && scaled.z_fail == 3); /* 10 / 4 */
  CHECK(xe_zpd_scale(0, 9) == 0 && xe_zpd_scale(5, 0) == 5 && xe_zpd_scale(13, 9) == 1 &&
        xe_zpd_scale(14, 9) == 2);
  CHECK(xe_zpd_half_a(7) == 4 && xe_zpd_half_b(7) == 3);
  CHECK(xe_zpd_half_a(0x100000003ull) == 2 && xe_zpd_half_b(0x100000003ull) == 1);
}

static void test_fast(void) {
  uint64_t a, b;
  start(false, false);
  xe_zpd_event(&zpd, 0x20, false); /* begin */
  a = segment();
  xe_zpd_event(&zpd, 0x40, false); /* end */
  /* Seen, as long as nobody knows. */
  CHECK(at(0x40) - at(0x20) == 1);
  xe_zpd_retire(&zpd, 1000, PATIENCE);
  CHECK(zpd.count == 1);
  answer(a, 500);
  xe_zpd_retire(&zpd, 1001, PATIENCE);
  CHECK(!zpd.count && at(0x40) - at(0x20) == 500);

  /* The last answer is the next guess, and nothing is written twice when it
   * was right. */
  a = segment();
  xe_zpd_event(&zpd, 0x40, false);
  CHECK(at(0x40) - at(0x20) == 1000);
  answer(a, 500);
  writes = 0;
  xe_zpd_retire(&zpd, 1002, PATIENCE);
  CHECK(!writes && !zpd.count);

  /* A wrong one puts all after it right, in one go. */
  xe_zpd_event(&zpd, 0x20, false);
  a = segment();
  xe_zpd_event(&zpd, 0x40, false);
  b = segment();
  xe_zpd_event(&zpd, 0x60, false);
  answer(b, 3);
  xe_zpd_retire(&zpd, 1003, PATIENCE);
  CHECK(at(0x40) - at(0x20) == 500); /* in order: a first */
  answer(a, 0);
  xe_zpd_retire(&zpd, 1004, PATIENCE);
  CHECK(at(0x40) == at(0x20) && at(0x60) - at(0x40) == 3 && !zpd.count);

  /* None seen last time is no guess, unless asked for. */
  xe_zpd_event(&zpd, 0x20, false);
  xe_zpd_event(&zpd, 0x40, false);
  CHECK(at(0x40) - at(0x20) == 1);

  /* A guess is in place for reports behind one that is late. */
  start(false, true);
  xe_zpd_event(&zpd, 0x20, false);
  a = segment();
  xe_zpd_event(&zpd, 0x40, false);
  b = segment();
  xe_zpd_event(&zpd, 0x60, false);
  answer(a, 100);
  xe_zpd_retire(&zpd, 1, PATIENCE);
  CHECK(zpd.count == 1 && at(0x40) - at(0x20) == 100 && at(0x60) - at(0x40) == 1);
  /* One the host never answers holds up nothing for ever. */
  xe_zpd_retire(&zpd, 2, PATIENCE);
  xe_zpd_retire(&zpd, 250, PATIENCE);
  CHECK(zpd.count == 1);
  xe_zpd_retire(&zpd, 251, PATIENCE);
  CHECK(!zpd.count && at(0x60) - at(0x40) == 1);
  answer(b, 9); /* too late */
  xe_zpd_event(&zpd, 0x20, false);
  a = segment();
  xe_zpd_event(&zpd, 0x40, false);
  answer(a, 0);
  xe_zpd_retire(&zpd, 300, PATIENCE);
  xe_zpd_event(&zpd, 0x20, false);
  segment();
  xe_zpd_event(&zpd, 0x40, false);
  CHECK(at(0x40) == at(0x20));
}

static void test_strict(void) {
  uint64_t a, b;
  start(true, false);
  CHECK(!xe_zpd_blocking(&zpd));
  xe_zpd_event(&zpd, 0x20, false);
  a = segment();
  xe_zpd_event(&zpd, 0x40, false);
  b = segment();
  segment();
  xe_zpd_event(&zpd, 0x60, true);
  xe_zpd_event(&zpd, 0x80, true); /* nothing drawn in it */
  CHECK(zpd.awaited == 2);
  xe_zpd_retire(&zpd, 1000, PATIENCE);
  xe_zpd_retire(&zpd, 9000, PATIENCE);
  CHECK(writes == 1 && zpd.count == 3); /* only the first has all */
  CHECK(xe_zpd_blocking(&zpd)->handle == b);
  answer(b, 5);
  answer(b, 6);
  /* All there, but the one before has to be written first. */
  CHECK(xe_zpd_blocking(&zpd)->handle == a);
  answer(a, 100);
  CHECK(!xe_zpd_blocking(&zpd));
  xe_zpd_retire(&zpd, 9001, PATIENCE);
  CHECK(!zpd.count && !zpd.awaited && writes == 4);
  CHECK(at(0x40) == 100 && at(0x60) == 111 && at(0x80) == 111);
  /* Given up: at least one sample. */
  segment();
  xe_zpd_event(&zpd, 0x20, true);
  xe_zpd_give_up(&zpd);
  xe_zpd_retire(&zpd, 9002, PATIENCE);
  CHECK(at(0x20) == 112);
}

/* Against a plain list, with more reports than the queue has. */
/* A report with a draw left out of it is not one of nothing seen. */
static void test_missed(void) {
  unsigned strict;
  for (strict = 0; strict < 2; ++strict) {
    xe_zpd_report *report;
    start(strict != 0, true);
    xe_zpd_event(&zpd, 0x100, false);
    xe_zpd_missed(&zpd);
    xe_zpd_missed(&zpd);
    CHECK(zpd.current.delta.z_pass == 1);
    xe_zpd_event(&zpd, 0x200, false);
    report = xe_zpd_at(&zpd, zpd.count - 1);
    CHECK(report->delta.z_pass == 1 && !zpd.current.delta.z_pass);
    zpd.current.delta.z_pass = 7;
    xe_zpd_missed(&zpd);
    CHECK(zpd.current.delta.z_pass == 7);
  }
}

static void test_full(void) {
  uint32_t i;
  uint64_t handle = 0;
  start(false, false);
  for (i = 0; i < XE_ZPD_REPORTS * 3; ++i) {
    if (i) handle = segment();
    xe_zpd_event(&zpd, 0x20 + (i % 60000) * 32, false);
    CHECK(zpd.count <= XE_ZPD_REPORTS);
  }
  CHECK(zpd.count == XE_ZPD_REPORTS && zpd.guesses <= XE_ZPD_GUESSES);
  /* Given up reports have one sample, as was guessed. */
  CHECK(at(0x20 + (i - 1) * 32) - at(0x20 + (i - 2) * 32) == 1);
  CHECK(xe_zpd_find(&zpd, handle) && !xe_zpd_find(&zpd, 1) && !xe_zpd_find(&zpd, 0));
  CHECK(!xe_zpd_find(&zpd, handle + 2));
  for (i = 0; i < XE_ZPD_REPORTS; ++i) answer(handle - i, 2);
  xe_zpd_retire(&zpd, 5, PATIENCE);
  CHECK(!zpd.count);
  i = XE_ZPD_REPORTS * 3;
  CHECK(at(0x20 + (i - 1) * 32) - at(0x20 + (i - 2) * 32) == 2);
}

static void test_random(void) {
  /* What a title reads in the end is what was drawn, in any order of answers. */
  uint64_t handles[64], samples[64];
  uint32_t order[64];
  uint32_t seed = 1, round, i, n, left, swap;
  start(false, true);
  for (round = 1; round < 3000; ++round) {
    n = 1 + (seed >> 8) % 40;
    xe_zpd_event(&zpd, 0x20, false);
    for (i = 0; i < n; ++i) {
      seed = seed * 1103515245u + 12345u;
      samples[i] = (seed >> 16) % 5;
      handles[i] = segment();
      order[i] = i;
      xe_zpd_event(&zpd, 0x40 + i * 32, false);
    }
    for (left = n; left; --left) {
      seed = seed * 1103515245u + 12345u;
      i = (seed >> 16) % left;
      swap = order[i];
      order[i] = order[left - 1];
      answer(handles[swap], samples[swap]);
      if (seed & 0x10000) xe_zpd_retire(&zpd, round, PATIENCE);
    }
    xe_zpd_retire(&zpd, round, PATIENCE);
    CHECK(!zpd.count);
    for (i = 0; i < n; ++i) CHECK(at(0x40 + i * 32) - at(0x20 + i * 32) == samples[i]);
    CHECK(xe_zpd_same(&zpd.counter, &zpd.guessed));
  }
}

int main(void) {
  test_missed();
  test_counts();
  test_fast();
  test_strict();
  test_full();
  test_random();
  start(false, false);
  xe_zpd_fake(&zpd, 0x20, 90);
  xe_zpd_fake(&zpd, 0x40, 89);
  CHECK(at(0x20) == 90 && at(0x40) == 179);
  puts("occlusion reports: PASS");
  return 0;
}
