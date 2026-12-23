/* libretro/core_input_slots.h: which controller slots are connected, and
 * the sticks' dead zone. */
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
  int16_t x, y;
  long ix, iy;
  unsigned long zeroed = 0, kept = 0;

  xe_input_slots_init(&slots);
  CHECK(slots.connected == 0 && slots.last_used == 0);
  /* Only a change is news. */
  CHECK(!xe_input_slots_mark(&slots, 2, 0));
  CHECK(xe_input_slots_mark(&slots, 2, 1) && slots.connected == 4);
  CHECK(!xe_input_slots_mark(&slots, 2, 1));
  CHECK(!xe_input_slots_mark(&slots, 2, 7) && slots.connected == 4);
  CHECK(xe_input_slots_mark(&slots, 0, 1) && slots.connected == 5);
  CHECK(xe_input_slots_mark(&slots, 2, 0) && slots.connected == 1);
  /* There is no fifth slot. */
  CHECK(!xe_input_slots_mark(&slots, 4, 1) && slots.connected == 1);
  CHECK(!xe_input_slots_mark(&slots, 255, 1) && slots.connected == 1);

  /* No dead zone asked for, or a senseless one: the stick is left alone. */
  x = 100; y = -50;
  xe_input_dead_zone(&x, &y, 32767, 32767, 0.0);
  CHECK(x == 100 && y == -50);
  xe_input_dead_zone(&x, &y, 32767, 32767, 1.0);
  CHECK(x == 100 && y == -50);
  xe_input_dead_zone(&x, &y, 32767, 32767, -0.5);
  CHECK(x == 100 && y == -50);

  /* A tenth of the travel: a stick pushed up and to the right stays if it
   * is past the zone and is centred if it is inside it. */
  x = 20000; y = 20000;
  xe_input_dead_zone(&x, &y, 32767, 32767, 0.1);
  CHECK(x == 20000 && y == 20000);
  x = 1000; y = 1000;
  xe_input_dead_zone(&x, &y, 32767, 32767, 0.1);
  CHECK(x == 0 && y == 0);
  /* Just inside the zone's edge and just outside it. */
  x = 2316; y = 2316;
  xe_input_dead_zone(&x, &y, 32767, 32767, 0.1);
  CHECK(x == 0 && y == 0);
  x = 2320; y = 2320;
  xe_input_dead_zone(&x, &y, 32767, 32767, 0.1);
  CHECK(x == 2320 && y == 2320);
  /* A controller that reports no travel has no zone. */
  x = 5; y = 5;
  xe_input_dead_zone(&x, &y, 0, 0, 0.5);
  CHECK(x == 5 && y == 5);

  /* Over the upper right quarter, against the rule worked out here: an
   * axis goes to 0 when it is under its share of the zone. */
  for (iy = 0; iy <= 32000; iy += 800)
    for (ix = 0; ix <= 32000; ix += 800) {
      double angle = atan2((double)iy, (double)ix);
      double zone_x = cos(angle) * 32767 * 0.25;
      double zone_y = sin(angle) * 32767 * 0.25;
      int16_t want_x = (int16_t)((ix > -zone_x && ix < zone_x) ? 0 : ix);
      int16_t want_y = (int16_t)((iy > -zone_y && iy < zone_y) ? 0 : iy);
      x = (int16_t)ix;
      y = (int16_t)iy;
      xe_input_dead_zone(&x, &y, 32767, 32767, 0.25);
      if (x != want_x || y != want_y) {
        printf("FAIL: dead zone at %ld, %ld\n", ix, iy);
        ++failures;
        ix = iy = 40000;
      } else if (!x && !y) {
        ++zeroed;
      } else {
        ++kept;
      }
    }
  CHECK(zeroed > 50 && kept > 1000);

  if (failures) return 1;
  printf("PASS: controller slots and stick dead zones\n");
  return 0;
}
