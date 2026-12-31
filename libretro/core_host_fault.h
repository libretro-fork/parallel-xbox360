/* Faults of the process: who wants to look at them, what they are, and the
 * registers of the thread where it stopped, read and changed in place. Takes no
 * lock and no memory. MSVC C89. */
#ifndef XE_CORE_HOST_FAULT_H
#define XE_CORE_HOST_FAULT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XE_FAULT_ACCESS 1 /* of memory */
#define XE_FAULT_INSTRUCTION 2 /* a breakpoint, or one there is not */

#define XE_FAULT_READS 1
#define XE_FAULT_WRITES 2
#define XE_FAULT_OTHER 0 /* it was to run there, or that is not known */

typedef struct xe_host_fault {
  int kind;
  int access; /* for XE_FAULT_ACCESS alone, as the next one */
  uint64_t address;
  void *context; /* the host's */
  void *more;
} xe_host_fault;

/* Whether the thread can go on, at the place its registers have then. It runs
 * in the thread, with the host's own way of doing floating point. */
typedef int (*xe_fault_handler)(xe_host_fault *fault, void *data);

/* Asked in this order, before anyone who was there earlier. What none of them
 * takes is for those, and they are asked as if there were none of these. Up to
 * eight, and zero if there are. Not from two threads at once. */
int xe_fault_install(xe_fault_handler handler, void *data);
void xe_fault_uninstall(xe_fault_handler handler, void *data);

uint64_t xe_fault_pc(const xe_host_fault *fault);
void xe_fault_set_pc(xe_host_fault *fault, uint64_t pc);
/* As instructions number them. x86-64 has 16, with the stack pointer as 4.
 * AArch64 has 31, and here the stack pointer after them. */
uint64_t xe_fault_register(const xe_host_fault *fault, unsigned index);
void xe_fault_set_register(xe_host_fault *fault, unsigned index,
    uint64_t value);
#if defined(__aarch64__) || defined(_M_ARM64)
#define XE_FAULT_STACK_POINTER 31
/* The low half of a vector register. The high one is zero after a write, as it
 * is after a load. */
uint64_t xe_fault_vector(const xe_host_fault *fault, unsigned index);
void xe_fault_set_vector(xe_host_fault *fault, unsigned index, uint64_t value);
#else
#define XE_FAULT_STACK_POINTER 4
#endif

/* Goes on in |thunk|, which must not return, and not where it stopped. It
 * starts as if it was called. */
void xe_fault_divert(xe_host_fault *fault, void (*thunk)(void));

#ifdef __cplusplus
}
#endif
#endif
