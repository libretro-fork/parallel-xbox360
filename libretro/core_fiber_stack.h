#ifndef XE_CORE_FIBER_STACK_H
#define XE_CORE_FIBER_STACK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Stacks for fibers. The lowest page of each is never usable, so one that is
 * used up faults there and does not run into other memory. Memory is taken as
 * the stack gets deeper: by the host itself, and on Windows, which only does
 * that for the stacks of threads, by a handler of faults. */

typedef struct xe_fiber_stack {
  void *base;    /* the lowest page */
  size_t total;  /* with that one */
  void *end;     /* where the fiber starts, downwards */
  size_t usable; /* below the end */
  void *record;
} xe_fiber_stack;

/* Of at least @size bytes. 0, with none, without memory. */
int xe_fiber_stack_new(xe_fiber_stack *stack, size_t size);
/* Not while it is run on. */
void xe_fiber_stack_free(xe_fiber_stack *stack);

/* The size of the stack that has the unusable page @address is in, or 0. For
 * who reports a fault. Takes no lock, so any fault may be asked about. */
size_t xe_fiber_stack_overflowed(const void *address);

/* Told of a stack that is used up, on Windows and on what is left of it. */
typedef void (*xe_fiber_stack_report)(size_t size, const void *address);
void xe_fiber_stack_set_report(xe_fiber_stack_report report);

/* When nothing runs on any more: the handler goes, which must not outlive the
 * module. The number of stacks there still are. The next new one starts over. */
unsigned xe_fiber_stacks_stop(void);

#ifdef __cplusplus
}
#endif
#endif
