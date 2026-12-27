/* How many hold a thing that more than one thread uses. Whoever lets go last
 * destroys it. */
#ifndef XE_CORE_HOLD_H
#define XE_CORE_HOLD_H

#include <boolean.h>
#include <retro_atomic.h>
#include <retro_inline.h>

typedef struct xe_hold {
  retro_atomic_int_t count;
} xe_hold;

/* Held once, by who made it. */
static INLINE void xe_hold_init(xe_hold *hold) {
  retro_atomic_int_init(&hold->count, 1);
}

/* By one who has it from somebody that holds it meanwhile. */
static INLINE void xe_hold_take(xe_hold *hold) {
  retro_atomic_fetch_add_int(&hold->count, 1);
}

/* True for the last: all that the others did with it is seen, and it is the
 * caller's to destroy. */
static INLINE bool xe_hold_let_go(xe_hold *hold) {
  return retro_atomic_fetch_sub_int(&hold->count, 1) == 1;
}

#endif
