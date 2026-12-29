/* libretro/core_enumerate.h: the size of an enumerator's next batch for a
 * start and a batch size that are the title's, and whether bytes at an
 * offset lie inside the room a buffer has. */
#include <stdio.h>

#include "libretro/core_enumerate.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

int main(void) {
  const size_t most = (size_t)-1;
  size_t total, current;

  /* Ten items, three at a time. */
  CHECK(xe_enum_take(10, 0, 3) == 3);
  CHECK(xe_enum_take(10, 3, 3) == 3);
  CHECK(xe_enum_take(10, 9, 3) == 1);
  CHECK(xe_enum_take(10, 7, 3) == 3);
  CHECK(xe_enum_take(10, 8, 3) == 2);
  /* At the end, and past it: nothing, where the subtraction wraps to a
   * count of all the batch. */
  CHECK(xe_enum_take(10, 10, 3) == 0);
  CHECK(xe_enum_take(10, 11, 3) == 0);
  CHECK(xe_enum_take(10, 0xFFFFFFFFu, 3) == 0);
  CHECK(xe_enum_take(10, most, 3) == 0);
  CHECK(xe_enum_take(10, most, most) == 0);
  CHECK(xe_enum_take(0, 1, 5) == 0);
  /* Nothing to enumerate, a batch of none, a batch of everything. */
  CHECK(xe_enum_take(0, 0, 5) == 0);
  CHECK(xe_enum_take(10, 0, 0) == 0);
  CHECK(xe_enum_take(10, 0, most) == 10);
  CHECK(xe_enum_take(10, 4, most) == 6);
  CHECK(xe_enum_take(most, 0, most) == most);
  CHECK(xe_enum_take(most, most - 1, 9) == 1);

  /* Never more than is left, never more than a batch, for every start
   * around a small list. */
  for (total = 0; total < 6; ++total) {
    for (current = 0; current < 9; ++current) {
      size_t batch;
      for (batch = 0; batch < 8; ++batch) {
        size_t take = xe_enum_take(total, current, batch);
        CHECK(take <= batch);
        CHECK(current + take <= total || take == 0);
        if (current < total && batch)
          CHECK(take == (total - current < batch ? total - current : batch));
        else
          CHECK(take == 0);
      }
    }
  }

  /* Room of 100 bytes. */
  CHECK(xe_enum_fits(100, 0, 100));
  CHECK(!xe_enum_fits(100, 0, 101));
  CHECK(xe_enum_fits(100, 60, 40));
  CHECK(!xe_enum_fits(100, 60, 41));
  CHECK(xe_enum_fits(100, 100, 0));
  CHECK(!xe_enum_fits(100, 100, 1));
  CHECK(!xe_enum_fits(100, 101, 0));
  CHECK(xe_enum_fits(100, 0, 0));
  CHECK(!xe_enum_fits(0, 0, 1));
  CHECK(xe_enum_fits(0, 0, 0));
  /* An offset and a size whose sum wraps. */
  CHECK(!xe_enum_fits(100, most, 2));
  CHECK(!xe_enum_fits(100, 2, most));
  CHECK(!xe_enum_fits(most, most, 1));
  CHECK(xe_enum_fits(most, most - 1, 1));
  CHECK(xe_enum_fits(most, 0, most));

  /* 100 items of 5 bytes, 7 at a time from the 11th on. */
  {
    xe_enum_items e;
    size_t i, count, next = 10;
    const uint8_t *batch;
    xe_enum_init(&e, 5, 7, next);
    CHECK(!xe_enum_batch(&e, most, &count) && !count);
    for (i = 0; i < 100; ++i) {
      uint8_t *item = xe_enum_add(&e);
      CHECK(item && !item[0] && !item[4]);
      if (item) memset(item, (int)i + 1, 5);
    }
    while ((batch = xe_enum_batch(&e, 35, &count)) != NULL) {
      CHECK(count == (next == 94 ? 6 : 7));
      for (i = 0; i < count * 5; ++i) CHECK(batch[i] == next + i / 5 + 1);
      next += count;
    }
    CHECK(next == 100 && !count);
    /* What has no room stays the next. */
    e.current = 98;
    CHECK(!xe_enum_batch(&e, 9, &count) && count == 2);
    CHECK(xe_enum_batch(&e, 10, &count) && count == 2);
    xe_enum_free(&e);
    /* One that never gives any. */
    xe_enum_init(&e, 0, 0, 0);
    CHECK(!xe_enum_add(&e) && !xe_enum_batch(&e, most, &count) && !count);
    xe_enum_free(&e);
  }

  if (failures) {
    printf("core_enumerate_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_enumerate_test: ok\n");
  return 0;
}
