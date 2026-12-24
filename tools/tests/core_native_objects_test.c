/* libretro/core_native_objects.h against a plain array, over growths. */
#define XE_NATIVE_OBJECTS_FIRST 4u
#include <stdio.h>
#include "core_native_objects.h"

#define ADDRESSES 5000u
static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      if (++failures > 20) exit(1); \
    } \
  } while (0)

int main(void)
{
  static uint32_t model[ADDRESSES];
  xe_native_objects s = {NULL, 0, 0};
  uint32_t state = 1, i, rows = 0;
  CHECK(!xe_native_objects_find(&s, 0x1000) && !xe_native_objects_find(&s, 0));
  CHECK(!xe_native_objects_put(&s, 0, 1));
  for (i = 0; i < 200000; ++i)
  {
    uint32_t at, address;
    state = state * 1664525u + 1013904223u;
    /* More and more of them, 16 bytes apart as events on a stack are. */
    at = (state >> 8) % (1 + i / 40 % ADDRESSES);
    address = 0x70000000u + at * 16;
    CHECK(xe_native_objects_find(&s, address) == model[at]);
    if (state & 0x80)
    {
      if (!model[at]) ++rows;
      model[at] = i + 1;
      CHECK(xe_native_objects_put(&s, address, i + 1));
      CHECK(xe_native_objects_find(&s, address) == i + 1);
    }
  }
  CHECK(s.count == rows && s.count <= s.capacity / 2 + 1);
  for (i = 0; i < ADDRESSES; ++i)
    CHECK(xe_native_objects_find(&s, 0x70000000u + i * 16) == model[i]);
  CHECK(!xe_native_objects_find(&s, 0x70000001u + ADDRESSES * 16));
  xe_native_objects_free(&s);
  CHECK(!xe_native_objects_find(&s, 0x70000000u));
  if (failures) return 1;
  printf("PASS: %u addresses of objects\n", (unsigned)rows);
  return 0;
}
