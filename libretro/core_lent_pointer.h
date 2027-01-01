/* A pointer that its owner changes and any thread may look behind for a moment.
 * Once the owner has taken it back he asks whether anyone is left, and keeps
 * what was behind it until nobody is. Neither side waits. */
#ifndef XE_CORE_LENT_POINTER_H
#define XE_CORE_LENT_POINTER_H

#include <retro_atomic.h>
#include <retro_inline.h>

typedef struct xe_lent_pointer {
  retro_atomic_ptr_t value;
  retro_atomic_int_t users;
} xe_lent_pointer;

static INLINE void xe_lent_pointer_init(xe_lent_pointer *lent) {
  retro_atomic_ptr_init(&lent->value, NULL);
  retro_atomic_int_init(&lent->users, 0);
}

/* To be given back in any case, null or not. */
static INLINE void *xe_lent_pointer_borrow(xe_lent_pointer *lent) {
  retro_atomic_fetch_add_int(&lent->users, 1);
  retro_atomic_thread_fence_seq_cst();
  return retro_atomic_load_acquire_ptr(&lent->value);
}

static INLINE void xe_lent_pointer_return(xe_lent_pointer *lent) {
  retro_atomic_fetch_sub_int(&lent->users, 1);
}

/* The owner's. */
static INLINE void xe_lent_pointer_set(xe_lent_pointer *lent, void *value) {
  retro_atomic_store_release_ptr(&lent->value, value);
}

static INLINE void *xe_lent_pointer_own(xe_lent_pointer *lent) {
  return retro_atomic_load_relaxed_ptr(&lent->value);
}

/* Nonzero if nobody looks behind a value it had before this one. */
static INLINE int xe_lent_pointer_settled(xe_lent_pointer *lent) {
  retro_atomic_thread_fence_seq_cst();
  return retro_atomic_load_acquire_int(&lent->users) == 0;
}

#endif
