/* The POSIX half needs more than C's own declarations. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "core_net_host.h"

#include <string.h>

#include "core_net_options.h"

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#define HOST_SOCKET(s) ((SOCKET)(s))
#else
#define HOST_SOCKET(s) ((int)(s))
#endif

/* Sending to a peer that is gone is an error here and never a signal. */
#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0
#endif

#define LARGEST_SPAN 0x7FFFFFFFu

int xe_net_host_start(void) {
#ifdef _WIN32
  WSADATA data;
  return WSAStartup(MAKEWORD(2, 2), &data) == 0;
#else
  return 1;
#endif
}

void xe_net_host_stop(void) {
#ifdef _WIN32
  WSACleanup();
#endif
}

uint32_t xe_net_wsa_error(int host_error) {
#ifdef _WIN32
  return (uint32_t)host_error;
#else
  /* Two names for one number on most hosts and not on all. */
  if (host_error == EAGAIN || host_error == EWOULDBLOCK)
    return XE_NET_WSAEWOULDBLOCK;
  switch (host_error) {
    case 0: return 0;
    case EINTR: return XE_NET_WSAEINTR;
    case EPERM:
    case EACCES: return 10013;
    case EFAULT: return 10014;
    case EINVAL: return XE_NET_WSAEINVAL;
    case ENFILE:
    case EMFILE: return 10024;
    case EINPROGRESS: return 10036;
    case EALREADY: return XE_NET_WSAEALREADY;
    case EBADF:
    case ENOTSOCK: return XE_NET_WSAENOTSOCK;
    case EDESTADDRREQ: return 10039;
    case EMSGSIZE: return XE_NET_WSAEMSGSIZE;
    case EPROTOTYPE: return 10041;
    case ENOPROTOOPT: return 10042;
    case EPROTONOSUPPORT: return 10043;
    case EOPNOTSUPP: return XE_NET_WSAEOPNOTSUPP;
    case EAFNOSUPPORT: return 10047;
    case EADDRINUSE: return 10048;
    case EADDRNOTAVAIL: return 10049;
    case ENETDOWN: return 10050;
    case ENETUNREACH: return 10051;
    case ENETRESET: return 10052;
    case ECONNABORTED: return 10053;
    case EPIPE:
    case ECONNRESET: return 10054;
    case ENOMEM:
    case ENOBUFS: return XE_NET_WSAENOBUFS;
    case EISCONN: return XE_NET_WSAEISCONN;
    case ENOTCONN: return XE_NET_WSAENOTCONN;
    case ESHUTDOWN: return XE_NET_WSAESHUTDOWN;
    case ETIMEDOUT: return XE_NET_WSAETIMEDOUT;
    case ECONNREFUSED: return 10061;
    case EHOSTDOWN: return 10064;
    case EHOSTUNREACH: return 10065;
    case ECANCELED: return 995;
    default: return 10107; /* WSASYSCALLFAILURE: no number of Winsock's */
  }
#endif
}

static uint32_t last_error(void) {
  uint32_t error = xe_net_wsa_error(xe_net_option_host_error());
  return error ? error : 10107u;
}

#ifndef _WIN32
static int interrupted(void) { return errno == EINTR; }
#endif

static void to_host(struct sockaddr_in *host, const xe_net_address *address) {
  memset(host, 0, sizeof(*host));
  host->sin_family = AF_INET;
  host->sin_port = htons(address->port);
  host->sin_addr.s_addr = htonl(address->ip);
}

static void from_host(xe_net_address *address, const struct sockaddr_in *host) {
  address->port = ntohs(host->sin_port);
  address->ip = ntohl(host->sin_addr.s_addr);
}

/* What every socket the core has is, however it came by it. */
static int prepare(uint64_t socket) {
#ifdef _WIN32
  u_long on = 1;
  return ioctlsocket(HOST_SOCKET(socket), FIONBIO, &on) == 0;
#else
  int handle = HOST_SOCKET(socket);
  int flags = fcntl(handle, F_GETFL, 0);
#ifdef SO_NOSIGPIPE
  int on = 1;
  setsockopt(handle, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  fcntl(handle, F_SETFD, FD_CLOEXEC);
  return flags >= 0 && fcntl(handle, F_SETFL, flags | O_NONBLOCK) >= 0;
#endif
}

uint32_t xe_net_host_open(int stream, uint64_t *out_socket) {
  uint32_t error;
#ifdef _WIN32
  SOCKET handle = socket(AF_INET, stream ? SOCK_STREAM : SOCK_DGRAM,
      stream ? IPPROTO_TCP : IPPROTO_UDP);
  if (handle == INVALID_SOCKET) return last_error();
#else
  int handle = socket(AF_INET, stream ? SOCK_STREAM : SOCK_DGRAM,
      stream ? IPPROTO_TCP : IPPROTO_UDP);
  if (handle < 0) return last_error();
#endif
  if (!prepare((uint64_t)handle)) {
    error = last_error();
    xe_net_host_close((uint64_t)handle);
    return error;
  }
  *out_socket = (uint64_t)handle;
  return 0;
}

void xe_net_host_close(uint64_t socket) {
#ifdef _WIN32
  closesocket(HOST_SOCKET(socket));
#else
  close(HOST_SOCKET(socket));
#endif
}

uint32_t xe_net_host_bind(uint64_t socket, const xe_net_address *address) {
  struct sockaddr_in host;
  int on = 1;
  to_host(&host, address);
  /* A title started again finds its ports free at once, without waiting for
   * the connections of the last run to be forgotten. Not when any port will
   * do: the host may then pick one that another such socket has. */
  if (address->port)
    setsockopt(HOST_SOCKET(socket), SOL_SOCKET, SO_REUSEADDR,
        (const char *)&on, sizeof(on));
  return bind(HOST_SOCKET(socket), (struct sockaddr *)&host, sizeof(host)) == 0
      ? 0 : last_error();
}

uint32_t xe_net_host_listen(uint64_t socket, int backlog) {
  return listen(HOST_SOCKET(socket), backlog) == 0 ? 0 : last_error();
}

uint32_t xe_net_host_accept(uint64_t socket, uint64_t *out_socket,
    xe_net_address *peer) {
  struct sockaddr_in host;
  uint32_t error;
#ifdef _WIN32
  SOCKET handle;
  int length = sizeof(host);
  memset(&host, 0, sizeof(host));
  handle = accept(HOST_SOCKET(socket), (struct sockaddr *)&host, &length);
  if (handle == INVALID_SOCKET) {
    /* It was there and is gone again: nobody is waiting. */
    if (WSAGetLastError() == WSAECONNRESET) return XE_NET_WSAEWOULDBLOCK;
    return last_error();
  }
#else
  int handle;
  socklen_t length;
  do {
    length = sizeof(host);
    memset(&host, 0, sizeof(host));
    handle = accept(HOST_SOCKET(socket), (struct sockaddr *)&host, &length);
  } while (handle < 0 && interrupted());
  if (handle < 0) {
    if (errno == ECONNABORTED || errno == EPROTO) return XE_NET_WSAEWOULDBLOCK;
    return last_error();
  }
#endif
  if (!prepare((uint64_t)handle)) {
    error = last_error();
    xe_net_host_close((uint64_t)handle);
    return error;
  }
  from_host(peer, &host);
  *out_socket = (uint64_t)handle;
  return 0;
}

uint32_t xe_net_host_connect(uint64_t socket, const xe_net_address *address) {
  struct sockaddr_in host;
  to_host(&host, address);
  if (connect(HOST_SOCKET(socket), (struct sockaddr *)&host,
          sizeof(host)) == 0)
    return 0;
#ifndef _WIN32
  /* An interrupted one goes on by itself. */
  if (errno == EINPROGRESS || errno == EINTR) return XE_NET_WSAEWOULDBLOCK;
#endif
  return last_error();
}

uint32_t xe_net_host_connected(uint64_t socket) {
  xe_net_option_note note;
  int error = 0;
  if (!xe_net_host_wait(socket, 1, 0)) return XE_NET_WSAEWOULDBLOCK;
  if (xe_net_option_host_get(socket, SOL_SOCKET, SO_ERROR, &error,
          sizeof(error), &note))
    return xe_net_wsa_error(note.host_error);
  return xe_net_wsa_error(error);
}

/* The flags but for waiting until all of it is there: the host refuses that,
 * or ignores it, on a socket that does not wait. */
static int message_flags(uint32_t flags) {
  return xe_net_message_flags(flags & ~8u);
}

uint32_t xe_net_host_receive(uint64_t socket, int stream, void *data,
    uint32_t size, uint32_t flags, xe_net_address *from, uint32_t *got) {
  struct sockaddr_in host;
#ifdef _WIN32
  WSABUF buffer;
  DWORD bytes = 0, host_flags = (DWORD)message_flags(flags);
  int length = sizeof(host), result;
  uint32_t error = 0;
  memset(&host, 0, sizeof(host));
  buffer.buf = (char *)data;
  buffer.len = size > LARGEST_SPAN ? LARGEST_SPAN : size;
  if (stream)
    result = WSARecv(HOST_SOCKET(socket), &buffer, 1, &bytes, &host_flags,
        NULL, NULL);
  else
    result = WSARecvFrom(HOST_SOCKET(socket), &buffer, 1, &bytes, &host_flags,
        (struct sockaddr *)&host, &length, NULL, NULL);
  if (result) {
    error = last_error();
    if (error != XE_NET_WSAEMSGSIZE) return error;
    bytes = buffer.len;
  }
  *got = (uint32_t)bytes;
#else
  struct iovec span;
  struct msghdr message;
  ssize_t bytes;
  uint32_t error;
  do {
    memset(&host, 0, sizeof(host));
    memset(&message, 0, sizeof(message));
    span.iov_base = data;
    span.iov_len = size > LARGEST_SPAN ? LARGEST_SPAN : size;
    message.msg_iov = &span;
    message.msg_iovlen = 1;
    if (!stream) {
      message.msg_name = &host;
      message.msg_namelen = sizeof(host);
    }
    bytes = recvmsg(HOST_SOCKET(socket), &message, message_flags(flags));
  } while (bytes < 0 && interrupted());
  if (bytes < 0) return last_error();
  error = !stream && (message.msg_flags & MSG_TRUNC) ? XE_NET_WSAEMSGSIZE : 0;
  *got = (uint32_t)bytes;
#endif
  if (from && !stream) from_host(from, &host);
  return error;
}

uint32_t xe_net_host_send(uint64_t socket, int stream,
    const xe_net_span *spans, unsigned count, uint32_t flags,
    const xe_net_address *to, uint32_t *sent) {
  struct sockaddr_in host;
  unsigned i;
#ifdef _WIN32
  WSABUF buffers[XE_NET_MAX_SPANS];
  DWORD bytes = 0;
  if (count > XE_NET_MAX_SPANS) return XE_NET_WSAEINVAL;
  for (i = 0; i < count; ++i) {
    buffers[i].buf = (char *)spans[i].data;
    buffers[i].len = spans[i].size;
  }
  /* A stream has one place to go, whatever address comes with the call. */
  if (to && !stream) {
    to_host(&host, to);
    if (WSASendTo(HOST_SOCKET(socket), buffers, (DWORD)count, &bytes,
            (DWORD)message_flags(flags), (struct sockaddr *)&host,
            sizeof(host), NULL, NULL))
      return last_error();
  } else if (WSASend(HOST_SOCKET(socket), buffers, (DWORD)count, &bytes,
                 (DWORD)message_flags(flags), NULL, NULL)) {
    return last_error();
  }
#else
  struct iovec buffers[XE_NET_MAX_SPANS];
  struct msghdr message;
  ssize_t bytes;
  uint32_t left = LARGEST_SPAN;
  if (count > XE_NET_MAX_SPANS) return XE_NET_WSAEINVAL;
  memset(&message, 0, sizeof(message));
  for (i = 0; i < count; ++i) {
    /* A host counts what it sent in an int's worth, and a stream goes out in
     * parts anyway. A datagram that long is refused either way. */
    uint32_t size = spans[i].size > left ? left : spans[i].size;
    buffers[i].iov_base = (void *)spans[i].data;
    buffers[i].iov_len = size;
    left -= size;
  }
  message.msg_iov = buffers;
  message.msg_iovlen = count;
  if (to && !stream) {
    to_host(&host, to);
    message.msg_name = &host;
    message.msg_namelen = sizeof(host);
  }
  do {
    bytes = sendmsg(HOST_SOCKET(socket), &message,
        message_flags(flags) | SEND_FLAGS);
  } while (bytes < 0 && interrupted());
  if (bytes < 0) return last_error();
#endif
  *sent = (uint32_t)bytes;
  return 0;
}

uint32_t xe_net_host_available(uint64_t socket, uint32_t *bytes) {
#ifdef _WIN32
  u_long count = 0;
  if (ioctlsocket(HOST_SOCKET(socket), FIONREAD, &count)) return last_error();
#else
  int count = 0;
  if (ioctl(HOST_SOCKET(socket), FIONREAD, &count) < 0) return last_error();
#endif
  *bytes = (uint32_t)count;
  return 0;
}

uint32_t xe_net_host_shutdown(uint64_t socket, int how) {
#ifdef _WIN32
  int host = how == 0 ? SD_RECEIVE : how == 1 ? SD_SEND : SD_BOTH;
#else
  int host = how == 0 ? SHUT_RD : how == 1 ? SHUT_WR : SHUT_RDWR;
#endif
  return shutdown(HOST_SOCKET(socket), host) == 0 ? 0 : last_error();
}

uint32_t xe_net_host_name(uint64_t socket, int peer, xe_net_address *name) {
  struct sockaddr_in host;
  int result;
#ifdef _WIN32
  int length = sizeof(host);
#else
  socklen_t length = sizeof(host);
#endif
  memset(&host, 0, sizeof(host));
  result = peer
      ? getpeername(HOST_SOCKET(socket), (struct sockaddr *)&host, &length)
      : getsockname(HOST_SOCKET(socket), (struct sockaddr *)&host, &length);
  if (result) return last_error();
  from_host(name, &host);
  return 0;
}

int xe_net_host_wait(uint64_t socket, int write, int timeout_ms) {
#ifdef _WIN32
  /* Not WSAPoll, which says nothing of a connection that was refused on any
   * Windows before 10 2004. */
  fd_set wanted, failed;
  struct timeval timeout;
  FD_ZERO(&wanted);
  FD_ZERO(&failed);
  FD_SET(HOST_SOCKET(socket), &wanted);
  FD_SET(HOST_SOCKET(socket), &failed);
  timeout.tv_sec = timeout_ms / 1000;
  timeout.tv_usec = timeout_ms % 1000 * 1000;
  return select(0, write ? NULL : &wanted, write ? &wanted : NULL,
             write ? &failed : NULL, &timeout) > 0;
#else
  struct pollfd wanted;
  wanted.fd = HOST_SOCKET(socket);
  wanted.events = write ? POLLOUT : POLLIN;
  wanted.revents = 0;
  return poll(&wanted, 1, timeout_ms) > 0;
#endif
}

unsigned xe_net_host_resolve(const char *name, uint32_t *ips, unsigned count) {
  struct addrinfo hints, *found = NULL, *entry;
  unsigned used = 0;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(name, NULL, &hints, &found)) return 0;
  for (entry = found; entry && used < count; entry = entry->ai_next) {
    struct sockaddr_in address;
    if (entry->ai_family != AF_INET ||
        (size_t)entry->ai_addrlen < sizeof(address))
      continue;
    memcpy(&address, entry->ai_addr, sizeof(address));
    ips[used++] = ntohl(address.sin_addr.s_addr);
  }
  freeaddrinfo(found);
  return used;
}
