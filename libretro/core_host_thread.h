#ifndef XENIA_LIBRETRO_CORE_HOST_THREAD_H_
#define XENIA_LIBRETRO_CORE_HOST_THREAD_H_

#include <stddef.h>
#include <stdint.h>

#include <retro_common_api.h>

#include "core_waitable.h"

/* The core's own threads. One goes on until its routine returns or it ends
 * itself: no other thread stops it where it stands, which could leave a lock
 * taken for good. MSVC C89. */

typedef struct xe_host_thread xe_host_thread;

/* As a host's own scale has them. The upper two may be refused, and it stays
 * as it is then. */
enum {
  XE_HOST_THREAD_LOWEST = 0,
  XE_HOST_THREAD_BELOW,
  XE_HOST_THREAD_NORMAL,
  XE_HOST_THREAD_ABOVE,
  XE_HOST_THREAD_HIGHEST
};

RETRO_BEGIN_DECLS

/* Runs |run| on a new thread, or, when it is |held|, once it is let go. Null
 * without memory or a thread. */
xe_host_thread *xe_host_thread_start(void (*run)(void *), void *userdata,
    size_t stack_size, int held);
/* Zero if it was let go before. */
int xe_host_thread_let_go(xe_host_thread *thread);
/* The caller is done with it, whether it runs or not. */
void xe_host_thread_release(xe_host_thread *thread);

/* Ends the calling thread, which has to be one of these. */
void xe_host_thread_exit(void);

/* Signaled for good once it ended. */
xe_waitable *xe_host_thread_ended(xe_host_thread *thread);
/* After that: returns when nothing is left of it on the host. Once does it. */
void xe_host_thread_join(xe_host_thread *thread);

/* Ends the wait it is in, or the next, of those that may be: they are given
 * what the calling thread's xe_host_thread_alert is, null for another's. */
void xe_host_thread_interrupt(xe_host_thread *thread);
retro_atomic_int_t *xe_host_thread_alert(void);

/* The host's number for it. */
uint32_t xe_host_thread_id(xe_host_thread *thread);
void xe_host_thread_set_priority(xe_host_thread *thread, int priority);
/* In UTF-8, cut at what the host has room for. */
void xe_host_thread_set_name(xe_host_thread *thread, const char *name);
/* The calling thread's, whoever made it. */
void xe_host_thread_name_self(const char *name);

RETRO_END_DECLS

#endif /* XENIA_LIBRETRO_CORE_HOST_THREAD_H_ */
