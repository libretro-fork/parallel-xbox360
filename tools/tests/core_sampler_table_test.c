/* The samplers by their parameters, against a plain list. */
#include "libretro/core_sampler_table.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static xe_sampler_table table;
/* In the order of their last use, the oldest first. */
static struct { uint32_t key, index; uint64_t submission; } plain[XE_SAMPLERS];
static uint32_t count, seed = 1;
static uint32_t rnd(uint32_t below) {
  seed = seed * 1103515245u + 12345u;
  return (seed >> 8) % below;
}

static void check_all(void) {
  uint32_t i, used = 0, index = table.oldest;
  CHECK(table.count == count);
  for (i = 0; i < count; ++i) {
    CHECK(index == plain[i].index + 1);
    CHECK(xe_sampler_find(&table, plain[i].key) == plain[i].index);
    CHECK(table.entries[index - 1].handle == ~(uint64_t)plain[i].key);
    CHECK(table.entries[index - 1].submission == plain[i].submission);
    index = table.entries[index - 1].newer;
  }
  CHECK(!index);
  for (i = 0; i < XE_SAMPLER_PLACES; ++i) used += table.places[i] != 0;
  CHECK(used == count);
}

static void drop(void) {
  CHECK(xe_sampler_oldest(&table)->key == plain[0].key);
  xe_sampler_drop_oldest(&table);
  CHECK(xe_sampler_find(&table, plain[0].key) == XE_SAMPLER_NONE);
  --count;
  memmove(plain, plain + 1, count * sizeof(plain[0]));
}

static void look_up(uint32_t key, uint32_t limit, uint64_t submission) {
  uint32_t index = xe_sampler_find(&table, key), i;
  for (i = 0; i < count && plain[i].key != key; ++i) {}
  CHECK((i == count) == (index == XE_SAMPLER_NONE));
  if (i == count) {
    if (count == limit) drop();
    index = xe_sampler_add(&table, key, ~(uint64_t)key, submission);
    CHECK(index < limit);
    plain[count].key = key; plain[count].index = index; plain[count].submission = submission;
    ++count;
    return;
  }
  CHECK(index == plain[i].index);
  xe_sampler_use(&table, index, submission);
  if (plain[i].submission != submission) {
    memmove(plain + i, plain + i + 1, (count - i - 1) * sizeof(plain[0]));
    plain[count - 1].key = key; plain[count - 1].index = index; plain[count - 1].submission = submission;
  }
}

int main(void) {
  static const uint32_t limits[] = {80, 1000, XE_SAMPLERS};
  uint32_t pass, step, i;
  CHECK(xe_sampler_find(&table, 0) == XE_SAMPLER_NONE && !xe_sampler_oldest(&table) && !xe_sampler_await(&table, 3));
  for (pass = 0; pass < 3; ++pass) {
    const uint32_t limit = limits[pass], keys = limit + limit / 4;
    uint64_t submission = 1;
    xe_sampler_table_clear(&table);
    count = 0;
    for (step = 0; step < 60000; ++step) {
      /* Few of the bits differ, as with samplers; 0 is one of them. */
      const uint32_t which = rnd(rnd(4) ? keys : 20);
      look_up((which & 63) | (which >> 6) << 14, limit, submission);
      if (!rnd(30)) ++submission;
      if (!rnd(2000) && count) drop();
      if (step % 500 == 0) check_all();
    }
    check_all();
    CHECK(count >= limit - 30);
    CHECK(xe_sampler_await(&table, 1) == plain[0].submission);
    CHECK(xe_sampler_await(&table, 40) == plain[39].submission);
    CHECK(xe_sampler_await(&table, count + 5) == plain[count - 1].submission);
  }
  /* Full, and the indices in the order they were made. */
  xe_sampler_table_clear(&table);
  for (i = 0; i < XE_SAMPLERS; ++i) CHECK(xe_sampler_add(&table, i * 977, i, 1) == i);
  CHECK(xe_sampler_add(&table, 5, 5, 1) == XE_SAMPLER_NONE);
  while (table.count) xe_sampler_drop_oldest(&table);
  CHECK(!table.oldest && !table.newest);
  for (i = 0; i < XE_SAMPLER_PLACES; ++i) CHECK(!table.places[i]);
  puts("samplers by parameters: PASS");
  return 0;
}
