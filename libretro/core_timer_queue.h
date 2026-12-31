/* Timers that call back on a thread of their own, as a Windows timer queue
 * does with WT_EXECUTEINTIMERTHREAD. A timer that is done is used again, so
 * setting one takes no memory once there have been a few. */
#ifndef XE_CORE_TIMER_QUEUE_H
#define XE_CORE_TIMER_QUEUE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xe_timer xe_timer;
typedef struct xe_timer_queue xe_timer_queue;

/* |started| is called on the new thread first, or null. Null without memory or
 * a thread. */
xe_timer_queue *xe_timer_queue_new(void (*started)(void));

/* Lets a callback finish, and ends the timers there are. They stay with who
 * has them. Not from a callback. */
void xe_timer_queue_free(xe_timer_queue *queue);

/* Calls back in |delay_us|, then every |interval_us| until it is ended, or only
 * once with 0. One that is late by more than an interval starts from there.
 * The caller has the timer until it releases it, which does not end it. Null
 * without memory. */
xe_timer *xe_timer_queue_add(xe_timer_queue *queue, void (*callback)(void *),
    void *userdata, int64_t delay_us, int64_t interval_us);

/* Ends it. No callback runs after this: it waits for one that does, so no lock
 * may be held that the callback takes. From the callback itself it returns at
 * once, and that was the last. */
void xe_timer_disarm(xe_timer *timer);

void xe_timer_retain(xe_timer *timer);
void xe_timer_release(xe_timer *timer);

/* Ends all there are, as xe_timer_disarm does. 0 if a callback took longer than
 * |timeout_us|, and from a callback. */
int xe_timer_queue_disarm_all(xe_timer_queue *queue, int64_t timeout_us);

/* No callback runs once this returned 1, until it is resumed. 0 if it took
 * longer than |timeout_us|, and from a callback. */
int xe_timer_queue_pause(xe_timer_queue *queue, int64_t timeout_us);
void xe_timer_queue_resume(xe_timer_queue *queue);

#ifdef __cplusplus
}
#endif
#endif
