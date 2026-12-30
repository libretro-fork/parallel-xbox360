#ifndef XENIA_LIBRETRO_CORE_DPC_QUEUE_H_
#define XENIA_LIBRETRO_CORE_DPC_QUEUE_H_

#include <stddef.h>
#include <stdint.h>

#include <queues/mpsc_stack.h>
#include <retro_atomic.h>
#include <retro_common_api.h>

#include "core_pointer_pool.h"

/* What one thread does for all the others, without a lock.
 *
 * The first queue is of procedure calls, each known by the guest address of
 * its KDPC. One that waits is not queued again, and can be taken back until
 * it is run. The queue remembers each address it has seen for good, a title
 * having few of them.
 *
 * The second is of things to be done some time from now, in the order they
 * came. Waking the thread is the caller's, after either says it took
 * something. */

#define XE_DPC_BUCKETS 64

typedef struct xe_dpc_queue {
  retro_atomic_ptr_t buckets[XE_DPC_BUCKETS];
  mpsc_stack_t queued;
  xe_pointer_pool spare; /* call records out of use */
  struct xe_dpc_entry *ready; /* the runner's, in order */
} xe_dpc_queue;

/* Lies in what is to be done. */
typedef struct xe_later {
  mpsc_stack_node_t node; /* first */
  struct xe_later *next;
  int64_t due_us;
} xe_later;

typedef struct xe_later_queue {
  mpsc_stack_t queued;
  xe_later *first, *last; /* the runner's */
} xe_later_queue;

RETRO_BEGIN_DECLS

void xe_dpc_queue_init(xe_dpc_queue *queue);
/* With no thread using it any more. What waits is forgotten. */
void xe_dpc_queue_free(xe_dpc_queue *queue);
/* Zero when it waits already, with the arguments it has, or without memory.
 * One that was taken back and comes again may keep its turn. */
int xe_dpc_queue_push(xe_dpc_queue *queue, uint32_t dpc, uint32_t arg1,
    uint32_t arg2);
/* Zero when it did not wait. */
int xe_dpc_queue_remove(xe_dpc_queue *queue, uint32_t dpc);
int xe_dpc_queue_has(xe_dpc_queue *queue, uint32_t dpc);
/* The runner's alone. Zero when none waits. It can be queued again from then
 * on, also by itself. */
int xe_dpc_queue_pop(xe_dpc_queue *queue, uint32_t *dpc, uint32_t *arg1,
    uint32_t *arg2);

void xe_later_queue_init(xe_later_queue *queue);
/* To be done at @due_us, on whatever clock the runner goes by, or once those
 * before it are. */
void xe_later_queue_push(xe_later_queue *queue, xe_later *item,
    int64_t due_us);
/* The runner's alone. The next one if it is due, or NULL with how long until
 * it is in *@wait_us, which is negative when there is none. INT64_MAX as the
 * time gives out all of them. */
xe_later *xe_later_queue_pop(xe_later_queue *queue, int64_t now_us,
    int64_t *wait_us);

RETRO_END_DECLS

#endif /* XENIA_LIBRETRO_CORE_DPC_QUEUE_H_ */
