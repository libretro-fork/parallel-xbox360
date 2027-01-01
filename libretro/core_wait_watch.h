/* On which processors threads wait for an object, and the highest priority
 * among them, so that a signal wakes those and no others, and looks at no
 * thread. Each processor writes its own. */
#ifndef XE_CORE_WAIT_WATCH_H
#define XE_CORE_WAIT_WATCH_H

#include <retro_atomic.h>
#include <retro_inline.h>

#define XE_WAIT_WATCH_CPUS 6

typedef struct xe_wait_watch {
  retro_atomic_int_t cpus[XE_WAIT_WATCH_CPUS]; /* threads << 8 | priority */
} xe_wait_watch;

static INLINE void xe_wait_watch_init(xe_wait_watch *watch) {
  int i;
  for (i = 0; i < XE_WAIT_WATCH_CPUS; ++i)
    retro_atomic_int_init(&watch->cpus[i], 0);
}

/* Before the thread looks whether it has to wait at all, with
 * retro_atomic_thread_fence_seq_cst() between the two. */
static INLINE void xe_wait_watch_add(xe_wait_watch *watch, int cpu,
    int priority) {
  const int old = retro_atomic_load_relaxed_int(&watch->cpus[cpu]);
  const int highest = old & 255;
  retro_atomic_store_release_int(&watch->cpus[cpu], ((old >> 8) + 1) << 8 |
      (old && highest > priority ? highest : priority));
}

static INLINE void xe_wait_watch_remove(xe_wait_watch *watch, int cpu) {
  const int old = retro_atomic_load_relaxed_int(&watch->cpus[cpu]);
  retro_atomic_store_release_int(&watch->cpus[cpu],
      old >> 8 > 1 ? old - 256 : 0);
}

/* After what the threads wait for, with the same fence between the two. The
 * priority is never too low, and -1 without a thread there. */
static INLINE int xe_wait_watch_priority(xe_wait_watch *watch, int cpu) {
  const int now = retro_atomic_load_acquire_int(&watch->cpus[cpu]);
  return now ? now & 255 : -1;
}

#endif
