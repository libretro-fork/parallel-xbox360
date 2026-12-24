/* libretro/core_resolve_staged.h against the plain rules, over random resolves,
 * reads and GPU progress: what is found is what its submission wrote, and the
 * GPU is never given room it still writes. */
#include <stdio.h>
#include <stdlib.h>
#include "core_resolve_staged.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      if (++failures > 20) exit(1); \
    } \
  } while (0)

#define PAGES (XE_RESOLVE_STAGED_BYTES >> 12)
#define KEYS 24

static xe_resolve_staged s;
static uint64_t written_by[PAGES]; /* the copy a page has, by number */
static uint64_t written_in[PAGES]; /* the submission that writes it */

static uint32_t next_random(void)
{
  static uint32_t state = 2463534242u;
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

static void rules(void)
{
  const xe_resolve_staged_copy *copy;
  uint32_t offset = 7, i;
  xe_resolve_staged_reset(&s);
  CHECK(!xe_resolve_staged_find(&s, 1, 1));
  copy = xe_resolve_staged_place(&s, 1, 5, 4, 0x1234, 0x2000, 1);
  CHECK(copy && copy->base == 0x1000 && copy->size == 0x3000);
  CHECK(xe_resolve_staged_find(&s, 1, 5) == copy);
  CHECK(!xe_resolve_staged_find(&s, 1, 4) && !xe_resolve_staged_find(&s, 0, 5));
  CHECK(xe_resolve_staged_at(copy, 0x1000, 0x3000, &offset) &&
        offset == copy->offset);
  CHECK(xe_resolve_staged_at(copy, 0x3000, 0x1000, &offset) &&
        offset == copy->offset + 0x2000);
  CHECK(!xe_resolve_staged_at(copy, 0xFFF, 1, &offset));
  CHECK(!xe_resolve_staged_at(copy, 0x3000, 0x1001, &offset));
  CHECK(!xe_resolve_staged_at(copy, 0x4000, 1, &offset));
  CHECK(!xe_resolve_staged_at(copy, 0x1000, UINT32_MAX, &offset));
  /* Resolved again: the last one only, and none once dropped. */
  copy = xe_resolve_staged_place(&s, 1, 5, 4, 0x1234, 0x2000, 1);
  CHECK(copy && copy->offset == 0x3000 && xe_resolve_staged_find(&s, 1, 5) == copy);
  xe_resolve_staged_drop(&s, 1);
  CHECK(!xe_resolve_staged_find(&s, 1, 5));
  /* None of these is one. */
  CHECK(!xe_resolve_staged_place(&s, 0, 5, 4, 0, 1, 1));
  CHECK(!xe_resolve_staged_place(&s, 1, 5, 4, 0, 0, 1));
  CHECK(!xe_resolve_staged_place(&s, 1, 5, 4, 0, XE_RESOLVE_STAGED_LARGEST + 1, 1));
  CHECK(!xe_resolve_staged_place(&s, 1, 5, 4, 1, XE_RESOLVE_STAGED_LARGEST, 1));
  CHECK(!xe_resolve_staged_place(&s, 1, 5, 4, UINT32_MAX, 2, 1));
  /* Only to wait for: no room, but a row, and rows run out as well. */
  xe_resolve_staged_reset(&s);
  for (i = 0; i < XE_RESOLVE_STAGED_COUNT; ++i)
    CHECK((copy = xe_resolve_staged_place(&s, i + 1, 9, 8, 0, 4096, 0)) != NULL &&
          !copy->size);
  CHECK(!s.next && !xe_resolve_staged_place(&s, 99, 10, 8, 0, 4096, 0));
  CHECK(xe_resolve_staged_find(&s, 1, 9) != NULL);
  CHECK(xe_resolve_staged_place(&s, 99, 10, 9, 0, 4096, 0) != NULL);
  CHECK(!xe_resolve_staged_find(&s, 1, 9) && xe_resolve_staged_find(&s, 2, 9));
}

int main(void)
{
  uint64_t last[KEYS + 1], last_in[KEYS + 1], submission = 1, completed = 0;
  uint64_t number = 0;
  unsigned long placed = 0, refused = 0, found = 0, lost = 0;
  unsigned step;
  rules();
  xe_resolve_staged_reset(&s);
  memset(last, 0, sizeof(last));
  memset(last_in, 0, sizeof(last_in));
  for (step = 0; step < 400000; ++step)
  {
    const uint32_t r = next_random() % 100;
    const uint64_t key = 1 + next_random() % KEYS;
    uint32_t page;
    if (r < 40)
    {
      const uint32_t length = 1 + next_random() %
          (next_random() % 4 ? 0x40000u : XE_RESOLVE_STAGED_LARGEST);
      const xe_resolve_staged_copy *copy = xe_resolve_staged_place(&s, key,
          submission, completed, next_random() & 0x1FFFFFFFu, length, 1);
      if (!copy) { ++refused; continue; }
      ++placed;
      CHECK(!(copy->offset & 4095) && !(copy->size & 4095) && copy->size);
      CHECK(copy->offset <= XE_RESOLVE_STAGED_BYTES - copy->size);
      ++number;
      for (page = copy->offset >> 12;
           page < (copy->offset + copy->size) >> 12; ++page)
      {
        CHECK(written_in[page] <= completed || written_in[page] == 0);
        written_by[page] = number;
        written_in[page] = submission;
      }
      last[key] = number;
      last_in[key] = submission;
    }
    else if (r < 70)
    {
      const xe_resolve_staged_copy *copy =
          xe_resolve_staged_find(&s, key, last_in[key]);
      if (!copy) { if (last[key]) ++lost; continue; }
      ++found;
      for (page = copy->offset >> 12;
           page < (copy->offset + copy->size) >> 12; ++page)
        CHECK(written_by[page] == last[key]);
    }
    else if (r < 75) { xe_resolve_staged_drop(&s, key); last[key] = 0; last_in[key] = 0; }
    else if (r < 88) ++submission;
    else if (completed + 1 < submission) completed += 1 + next_random() % (submission - 1 - completed);
  }
  CHECK(placed > 10000 && refused > 100 && found > 10000 && lost > 100);
  if (failures) return 1;
  printf("PASS: staged resolves: %lu placed, %lu refused, %lu read\n", placed, refused, found);
  return 0;
}
