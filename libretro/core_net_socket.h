#ifndef XENIA_LIBRETRO_CORE_NET_SOCKET_H_
#define XENIA_LIBRETRO_CORE_NET_SOCKET_H_

#include <stdint.h>

#include <retro_atomic.h>
#include <retro_common_api.h>

#include "core_net_host.h"

/* A title's socket, which any of its threads may use while another closes
 * it, and the events it asked for with WSAEventSelect.
 *
 * Nothing here takes a lock. Whoever uses the socket is counted; one that is
 * closed takes no more users and goes when the last has left. */

/* Winsock's FD_* events. */
#define XE_NET_FD_READ 0x01
#define XE_NET_FD_WRITE 0x02
#define XE_NET_FD_OOB 0x04
#define XE_NET_FD_ACCEPT 0x08
#define XE_NET_FD_CONNECT 0x10
#define XE_NET_FD_CLOSE 0x20
#define XE_NET_FD_ALL 0x3F

/* What a stream has come to. A datagram socket stays idle and is usable. */
enum {
  XE_NET_IDLE = 0,
  XE_NET_LISTENING,
  XE_NET_CONNECTING,
  XE_NET_CONNECTED
};

/* One thread that waits on every socket with an event to signal. It starts
 * with the first of them, so a title that never asks for one has none. */
typedef struct xe_net_watcher xe_net_watcher;

typedef struct xe_net_socket {
  retro_atomic_int_t users; /* and whether it is closed */
  retro_atomic_int_t phase;
  retro_atomic_ptr_t watch; /* from the first event selected on */
  uint64_t handle;
  int stream;
} xe_net_socket;

RETRO_BEGIN_DECLS

/* @signal and @release are called with the objects xe_net_socket_select is
 * given, on the watcher's thread or on one that stops or closes something.
 * Returns NULL when the host has no sockets to give. */
xe_net_watcher *xe_net_watcher_new(void (*signal)(void *object),
    void (*release)(void *object));
/* One thread, once no other uses the sockets any more. Every object is
 * released when it returns. Sockets may still be closed afterwards. */
void xe_net_watcher_stop(xe_net_watcher *watcher);
/* The maker has one hold, and whoever else keeps the pointer another. */
void xe_net_watcher_hold(xe_net_watcher *watcher);
void xe_net_watcher_release(xe_net_watcher *watcher);

/* A socket that is closed, which is how each begins. */
void xe_net_socket_init(xe_net_socket *socket);
/* Makes the host socket @handle that of @socket, before any other thread
 * knows it. */
void xe_net_socket_adopt(xe_net_socket *socket, uint64_t handle, int stream,
    int phase);
/* Between the two the host socket is there and stays the one it is. Enter
 * returns 0 for one that is closed. */
int xe_net_socket_enter(xe_net_socket *socket);
void xe_net_socket_leave(xe_net_socket *socket);
/* May be called twice. */
void xe_net_socket_close(xe_net_socket *socket);

/* The rest only between enter and leave. */

/* A stream became @phase, and what can come of that is looked out for. */
void xe_net_socket_set_phase(xe_net_socket *socket, int phase);
/* Signals @object, whose reference it takes, on each of @events, as Winsock
 * does: once for each time something new can be done. Reading makes the next
 * XE_NET_FD_READ due, accepting the next XE_NET_FD_ACCEPT, and a send that
 * had no room the next XE_NET_FD_WRITE. @object NULL ends it. Returns 0 or a
 * Winsock error, with the reference given back. */
uint32_t xe_net_socket_select(xe_net_socket *socket, xe_net_watcher *watcher,
    void *object, int events);
/* Makes @events due again. Free for a socket that selected none. */
void xe_net_socket_rearm(xe_net_socket *socket, int events);

RETRO_END_DECLS

#endif /* XENIA_LIBRETRO_CORE_NET_SOCKET_H_ */
