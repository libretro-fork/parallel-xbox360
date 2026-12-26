/* The host's occlusion queries against a plain list of them. */
#include "libretro/core_query_slots.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static xe_query_slots slots;
static unsigned char used[XE_QUERY_SLOTS], stale[XE_QUERY_SLOTS], marked[XE_QUERY_SLOTS];
static uint32_t held[XE_QUERY_SLOTS], uses[XE_QUERY_SLOTS];
static uint32_t seed = 1;
static uint32_t rnd(uint32_t below) {
  seed = seed * 1103515245u + 12345u;
  return (seed >> 12) % below;
}

static void test_runs(void) {
  static xe_query_set set, with;
  xe_query_run run;
  uint32_t round, i, from, expected;
  CHECK(!xe_query_next(&set, NULL, 0, &run));
  for (round = 0; round < 300; ++round) {
    const uint32_t density = 1 + rnd(40);
    memset(&set, 0, sizeof(set)); memset(&with, 0, sizeof(with));
    memset(marked, 0, sizeof(marked));
    /* Long runs too, over words, and to both ends. */
    for (i = 0; i < XE_QUERY_SLOTS;) {
      const uint32_t length = round % 3 ? 1 + rnd(200) : 1;
      const bool in = rnd(density) == 0;
      uint32_t n;
      for (n = 0; n < length && i < XE_QUERY_SLOTS; ++n, ++i) {
        const bool also = round % 2 == 0 || rnd(50) != 0;
        if (in) { xe_query_put(&set, i); xe_query_put(&set, i); }
        if (also) xe_query_put(&with, i);
        marked[i] = (unsigned char)(in && also);
      }
    }
    from = 0; i = 0;
    while (xe_query_next(&set, round % 2 ? &with : NULL, from, &run)) {
      while (i < run.start) CHECK(!marked[i++]);
      CHECK(run.count);
      for (expected = run.count; expected; --expected) CHECK(marked[i++]);
      CHECK(i == XE_QUERY_SLOTS || !marked[i]);
      from = run.start + run.count;
    }
    while (i < XE_QUERY_SLOTS) CHECK(!marked[i++]);
    for (i = 0; i < XE_QUERY_SLOTS; ++i) xe_query_take(&set, i);
    CHECK(!set.count && !xe_query_next(&set, NULL, 0, &run));
  }
  for (i = 0; i < 32; ++i) CHECK(xe_query_low_bit(0xFFFFFFFFu << i) == i);
  CHECK(!xe_query_next(&set, NULL, XE_QUERY_SLOTS, &run));
}

static void test_use(bool counters) {
  uint32_t count = 0, i, step, use, slot, dirty = counters ? XE_QUERY_SLOTS : 0;
  xe_query_run run;
  xe_query_slots_reset(&slots, counters);
  memset(used, 0, sizeof(used)); memset(stale, counters, sizeof(stale));
  for (step = 0; step < 400000; ++step) {
    const uint32_t what = rnd(1000);
    /* Nearly none, nearly all, and all of them. */
    const uint32_t aim = step / 40000 % 2 ? 900 : 100;
    if (what == 999) {
      uint32_t from = 0;
      while (xe_query_next_stale(&slots, from, &run)) {
        for (i = run.start; i < run.start + run.count; ++i) {
          CHECK(!used[i] && stale[i]);
          stale[i] = 0; --dirty;
        }
        from = run.start + run.count;
      }
      xe_query_cleaned(&slots);
      CHECK(!dirty && !slots.unused_stale);
    } else if (what < aim) {
      slot = xe_query_acquire(&slots, &use);
      if (count == XE_QUERY_SLOTS) { CHECK(slot == XE_QUERY_NONE); continue; }
      CHECK(slot < XE_QUERY_SLOTS && !used[slot] && xe_query_is(&slots, slot, use));
      /* A clean one as long as there is one. */
      CHECK(!stale[slot] || dirty == XE_QUERY_SLOTS - count);
      CHECK(xe_query_has(&slots.stale, slot) == (stale[slot] != 0));
      if (stale[slot]) {
        --dirty;
        if (rnd(2)) { stale[slot] = 0; xe_query_take(&slots.stale, slot); }
      }
      used[slot] = 1; held[count] = slot; uses[slot] = use; ++count;
    } else if (count) {
      const bool counted = counters && rnd(2);
      i = rnd(count); slot = held[i]; held[i] = held[--count];
      CHECK(!xe_query_release(&slots, slot, uses[slot] - 1, false));
      CHECK(xe_query_release(&slots, slot, uses[slot], counted));
      CHECK(!xe_query_release(&slots, slot, uses[slot], counted));
      if (counted) stale[slot] = 1;
      if (stale[slot]) ++dirty;
      used[slot] = 0;
    }
    CHECK(slots.unused.count == XE_QUERY_SLOTS - count && slots.unused_stale == dirty);
  }
  CHECK(!xe_query_is(&slots, XE_QUERY_NONE, 0));
  while (xe_query_acquire(&slots, &use) != XE_QUERY_NONE) ++count;
  CHECK(count == XE_QUERY_SLOTS && !slots.unused_stale);
}

static void test_answers(void) {
  xe_query_answer answer, got;
  uint32_t sent = 0, received = 0, i;
  xe_query_slots_reset(&slots, false);
  memset(&answer, 0, sizeof(answer));
  CHECK(!xe_query_oldest(&slots) && !xe_query_arrived(&slots, 100, &got));
  for (i = 1; i < 60; ++i) {
    uint32_t n = i % 9 == 0 ? XE_QUERY_SLOTS - slots.count : rnd(XE_QUERY_SLOTS - slots.count + 1);
    while (n--) {
      answer.submission = i; answer.report = sent++; answer.slot = sent;
      xe_query_expect(&slots, &answer);
    }
    CHECK(slots.count <= XE_QUERY_SLOTS);
    while (xe_query_arrived(&slots, i - i % 3, &got)) {
      CHECK(got.report == received && got.submission <= i - i % 3);
      ++received;
    }
    CHECK(!slots.count || xe_query_oldest(&slots)->report == received);
  }
  CHECK(sent - received == slots.count && received > XE_QUERY_SLOTS);
}

int main(void) {
  test_runs();
  test_use(false);
  test_use(true);
  test_answers();
  puts("host queries: PASS");
  return 0;
}
