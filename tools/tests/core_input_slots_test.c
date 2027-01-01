/* libretro/core_input_slots.h: which controller slots are connected, and which
 * was used last. */
#include <stdio.h>

#include "libretro/core_input_slots.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

int main(void) {
  xe_input_slots slots;

  xe_input_slots_init(&slots);
  CHECK(!xe_input_slots_connected(&slots) && !xe_input_slots_last_used(&slots));
  /* Only a change is news. */
  CHECK(!xe_input_slots_mark(&slots, 2, 0));
  CHECK(xe_input_slots_mark(&slots, 2, 1));
  CHECK(xe_input_slots_connected(&slots) == 4);
  CHECK(!xe_input_slots_mark(&slots, 2, 1));
  CHECK(!xe_input_slots_mark(&slots, 2, 7));
  CHECK(xe_input_slots_connected(&slots) == 4);
  CHECK(xe_input_slots_mark(&slots, 0, 1));
  CHECK(xe_input_slots_connected(&slots) == 5);
  CHECK(xe_input_slots_mark(&slots, 2, 0));
  CHECK(xe_input_slots_connected(&slots) == 1);
  /* There is no fifth slot. */
  CHECK(!xe_input_slots_mark(&slots, 4, 1));
  CHECK(!xe_input_slots_mark(&slots, 255, 1));
  CHECK(xe_input_slots_connected(&slots) == 1);
  xe_input_slots_use(&slots, 3);
  xe_input_slots_use(&slots, 3);
  CHECK(xe_input_slots_last_used(&slots) == 3);
  if (failures) return 1;
  printf("Input slots: news of a connection comes once\n");
  return 0;
}
