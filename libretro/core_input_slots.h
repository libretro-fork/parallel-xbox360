#ifndef XENIA_LIBRETRO_CORE_INPUT_SLOTS_H_
#define XENIA_LIBRETRO_CORE_INPUT_SLOTS_H_

#include <stdint.h>

#include <retro_atomic.h>
#include <retro_inline.h>

/* What the input system keeps about the console's four controller slots: which
 * are connected and which was used last. For any thread of the title. */

#define XE_INPUT_SLOTS 4

typedef struct xe_input_slots {
  retro_atomic_int_t connected; /* Bit n: slot n has a controller. */
  retro_atomic_int_t last_used;
} xe_input_slots;

static INLINE void xe_input_slots_init(xe_input_slots *slots) {
  retro_atomic_int_init(&slots->connected, 0);
  retro_atomic_int_init(&slots->last_used, 0);
}

static INLINE uint32_t xe_input_slots_connected(const xe_input_slots *slots) {
  return (uint32_t)retro_atomic_load_acquire_int(&slots->connected);
}

static INLINE uint32_t xe_input_slots_last_used(const xe_input_slots *slots) {
  return (uint32_t)retro_atomic_load_acquire_int(&slots->last_used);
}

/* Notes whether @slot has a controller. Returns 1 when that is news, which it
 * is to one thread. */
static INLINE int xe_input_slots_mark(xe_input_slots *slots, unsigned slot,
    int connected) {
  int bit;
  if (slot >= XE_INPUT_SLOTS) return 0;
  bit = 1 << slot;
  if (!(xe_input_slots_connected(slots) & (uint32_t)bit) == !connected)
    return 0;
  if (connected)
    return !(retro_atomic_fetch_or_int(&slots->connected, bit) & bit);
  return (retro_atomic_fetch_and_int(&slots->connected, ~bit) & bit) != 0;
}

static INLINE void xe_input_slots_use(xe_input_slots *slots, unsigned slot) {
  if (xe_input_slots_last_used(slots) != slot)
    retro_atomic_store_release_int(&slots->last_used, (int)slot);
}

#endif
