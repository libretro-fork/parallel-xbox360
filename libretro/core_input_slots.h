#ifndef XENIA_LIBRETRO_CORE_INPUT_SLOTS_H_
#define XENIA_LIBRETRO_CORE_INPUT_SLOTS_H_

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_inline.h>

/* What the input system keeps about the console's four controller slots:
 * which are connected, which was used last, and how far each one's sticks
 * travel, for the dead zone. A fixed block with no allocation behind it. */

#define XE_INPUT_SLOTS 4

typedef struct xe_input_slots {
  uint32_t connected;  /* Bit n: slot n has a controller. */
  uint32_t last_used;
  /* The travel of the left stick's x and y and the right stick's x and y,
   * as the controller's capabilities gave them. */
  uint16_t travel[XE_INPUT_SLOTS][4];
} xe_input_slots;

static INLINE void xe_input_slots_init(xe_input_slots *slots) {
  memset(slots, 0, sizeof(*slots));
}

/* Notes whether @slot has a controller. Returns 1 when that is news. */
static INLINE int xe_input_slots_mark(xe_input_slots *slots, unsigned slot,
    int connected) {
  uint32_t bit;
  if (slot >= XE_INPUT_SLOTS) return 0;
  bit = (uint32_t)1 << slot;
  if (!(slots->connected & bit) == !connected) return 0;
  slots->connected ^= bit;
  return 1;
}

/* One stick's dead zone: an axis is set to 0 while it is inside the share
 * @fraction of its travel that the stick's direction gives it. A fraction
 * outside 0 to 1, both excluded, leaves the stick alone. */
static INLINE void xe_input_dead_zone(int16_t *x, int16_t *y,
    unsigned travel_x, unsigned travel_y, double fraction) {
  double angle, zone_x, zone_y;
  if (!(fraction > 0.0 && fraction < 1.0)) return;
  angle = atan2((double)*y, (double)*x);
  zone_y = sin(angle) * (travel_y * fraction);
  zone_x = cos(angle) * (travel_x * fraction);
  if (*y > -zone_y && *y < zone_y) *y = 0;
  if (*x > -zone_x && *x < zone_x) *x = 0;
}

#endif
