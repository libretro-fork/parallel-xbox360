#ifndef XENIA_LIBRETRO_CORE_WAITABLE_H_
#define XENIA_LIBRETRO_CORE_WAITABLE_H_

#include <stdint.h>

#include <retro_atomic.h>
#include <retro_common_api.h>

/* Events and semaphores to wait on, alone or several at once, as Windows has
 * them, without a lock.
 *
 * All there is to one is a word: how many waits it lets through, whether
 * anyone sleeps for it, and how often it was changed. Who sleeps does so on
 * eventcounts that belong to the process and never go away, so a signal's
 * one step on the word is the last time it looks at the object. A waiter may
 * free it as soon as its wait returns, on its own stack or not. */

typedef struct xe_waitable {
  retro_atomic_ptr_t word;
  uint32_t most; /* of a semaphore, or 1 */
  int manual;    /* an event that lets everyone through until it is reset */
} xe_waitable;

/* More than Windows waits for at once is refused. */
#define XE_WAITABLE_MOST 64

enum { XE_WAIT_DONE = 0, XE_WAIT_TIMEOUT, XE_WAIT_REFUSED };

RETRO_BEGIN_DECLS

/* Before any other call that signals or waits. Once is enough. */
void xe_waitables_start(void);

/* Called by a thread each time it is about to sleep, and may end it there.
 * NULL to begin with, and to be set before anyone waits. */
extern void (*xe_waitable_before_sleep)(void);
/* Has every thread that sleeps look again, and pass by there. */
void xe_waitables_wake_all(void);

void xe_waitable_init_event(xe_waitable *w, int manual, int signaled);
void xe_waitable_init_semaphore(xe_waitable *w, uint32_t count, uint32_t most);

void xe_waitable_set(xe_waitable *w);
void xe_waitable_reset(xe_waitable *w);
/* Zero, with nothing changed, when it would be more than the most. */
int xe_waitable_release(xe_waitable *w, uint32_t count, uint32_t *before);

/* Nonzero when a wait would not have to: the wait is over then. */
int xe_waitable_try(xe_waitable *w);
/* Waits as long as it takes when @timeout_ms is negative. */
int xe_waitable_wait(xe_waitable *w, int64_t timeout_ms);
/* Waits for one of them, the first in the list if there is a choice, or for
 * all of them at one time, and changes none until then. *@index is the one it
 * was. All of them is refused for a list with one in it twice. */
int xe_waitable_wait_many(xe_waitable *const *list, unsigned count, int all,
    int64_t timeout_ms, unsigned *index);

RETRO_END_DECLS

#endif /* XENIA_LIBRETRO_CORE_WAITABLE_H_ */
