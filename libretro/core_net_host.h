#ifndef XENIA_LIBRETRO_CORE_NET_HOST_H_
#define XENIA_LIBRETRO_CORE_NET_HOST_H_

#include <stdint.h>

#include <retro_common_api.h>

/* The host's IPv4 sockets with Winsock's manners.
 *
 * Every socket here is non-blocking for all its life: a call that has to
 * wait for something says XE_NET_WSAEWOULDBLOCK, and whether the title sees
 * that or a call that takes its time is its caller's affair. Everything
 * returns 0 or a Winsock error code, and addresses are in the host's byte
 * order. */

#define XE_NET_WSAEINTR 10004u
#define XE_NET_WSAEINVAL 10022u
#define XE_NET_WSAEWOULDBLOCK 10035u
#define XE_NET_WSAEALREADY 10037u
#define XE_NET_WSAENOTSOCK 10038u
#define XE_NET_WSAEMSGSIZE 10040u
#define XE_NET_WSAEOPNOTSUPP 10045u
#define XE_NET_WSAEISCONN 10056u
#define XE_NET_WSAENOTCONN 10057u
#define XE_NET_WSAENOBUFS 10055u
#define XE_NET_WSAESHUTDOWN 10058u
#define XE_NET_WSAETIMEDOUT 10060u

/* The most pieces one send is put together from. */
#define XE_NET_MAX_SPANS 16

typedef struct xe_net_address {
  uint32_t ip;
  uint16_t port;
} xe_net_address;

typedef struct xe_net_span {
  const uint8_t *data;
  uint32_t size;
} xe_net_span;

RETRO_BEGIN_DECLS

/* Winsock wants to be started before the first socket, once for each stop.
 * Nothing elsewhere. Returns 0 when there are no sockets to be had. */
int xe_net_host_start(void);
void xe_net_host_stop(void);

/* The host's error, errno or WSAGetLastError(), as Winsock's. */
uint32_t xe_net_wsa_error(int host_error);

uint32_t xe_net_host_open(int stream, uint64_t *out_socket);
void xe_net_host_close(uint64_t socket);
uint32_t xe_net_host_bind(uint64_t socket, const xe_net_address *address);
uint32_t xe_net_host_listen(uint64_t socket, int backlog);
uint32_t xe_net_host_accept(uint64_t socket, uint64_t *out_socket,
    xe_net_address *peer);
/* Says XE_NET_WSAEWOULDBLOCK for a connection under way, as Winsock does and
 * no other host. xe_net_host_connected tells what became of it, with the
 * same answer for as long as nothing has. */
uint32_t xe_net_host_connect(uint64_t socket, const xe_net_address *address);
uint32_t xe_net_host_connected(uint64_t socket);
/* @flags are the title's. A datagram longer than @size fills it and is
 * XE_NET_WSAEMSGSIZE, with *@from and *@got set. *@from, which may be NULL,
 * is written for datagrams alone. */
uint32_t xe_net_host_receive(uint64_t socket, int stream, void *data,
    uint32_t size, uint32_t flags, xe_net_address *from, uint32_t *got);
/* One datagram, or as much of a stream as goes now, from up to
 * XE_NET_MAX_SPANS pieces where they are. @to may be NULL. */
uint32_t xe_net_host_send(uint64_t socket, int stream,
    const xe_net_span *spans, unsigned count, uint32_t flags,
    const xe_net_address *to, uint32_t *sent);
uint32_t xe_net_host_available(uint64_t socket, uint32_t *bytes);
/* @how is Winsock's: 0 receives, 1 sends, 2 both. */
uint32_t xe_net_host_shutdown(uint64_t socket, int how);
uint32_t xe_net_host_name(uint64_t socket, int peer, xe_net_address *name);
/* Waits up to @timeout_ms for something to read, or room to write or the end
 * of a connection attempt. */
int xe_net_host_wait(uint64_t socket, int write, int timeout_ms);

/* The IPv4 addresses of @name, at most @count of them, which can take as
 * long as the resolver does. Returns how many. */
unsigned xe_net_host_resolve(const char *name, uint32_t *ips, unsigned count);

RETRO_END_DECLS

#endif /* XENIA_LIBRETRO_CORE_NET_HOST_H_ */
