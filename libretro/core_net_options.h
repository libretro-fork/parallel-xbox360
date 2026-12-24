#ifndef XENIA_LIBRETRO_CORE_NET_OPTIONS_H_
#define XENIA_LIBRETRO_CORE_NET_OPTIONS_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#endif

#include <retro_inline.h>

/* The guest's setsockopt() and getsockopt(), on a host socket.
 *
 * The guest names options by Winsock's numbers and passes their values
 * big-endian, in Winsock's shapes: a 32-bit flag or number, a linger of two
 * 16-bit fields, a timeout in milliseconds. None of that can go to the host
 * as it comes. Only Windows shares the numbers, no host shares the byte
 * order, and elsewhere a linger is two ints and a timeout a timeval. So
 * each option the core knows is taken apart here and given to the host in
 * the host's shape, and read back the same way. */

#define XE_NET_LEVEL_SOCKET 0xFFFFu
#define XE_NET_LEVEL_TCP 6u

#define XE_NET_SO_REUSEADDR 0x0004u
#define XE_NET_SO_KEEPALIVE 0x0008u
#define XE_NET_SO_BROADCAST 0x0020u
#define XE_NET_SO_LINGER 0x0080u
#define XE_NET_SO_DONTLINGER 0xFFFFFF7Fu
#define XE_NET_SO_EXCLUSIVEADDRUSE 0xFFFFFFFBu
#define XE_NET_SO_SNDBUF 0x1001u
#define XE_NET_SO_RCVBUF 0x1002u
#define XE_NET_SO_SNDTIMEO 0x1005u
#define XE_NET_SO_RCVTIMEO 0x1006u
#define XE_NET_SO_ERROR 0x1007u
#define XE_NET_SO_TYPE 0x1008u
#define XE_NET_TCP_NODELAY 0x0001u

/* What the calls return besides 0: two Winsock error codes of their own,
 * and this when the host refused, with its error in the note. */
#define XE_NET_WSAEFAULT 10014
#define XE_NET_WSAENOPROTOOPT 10042
#define XE_NET_HOST_ERROR (-1)

typedef struct xe_net_option_note {
  /* The host's error, errno or WSAGetLastError(), after
   * XE_NET_HOST_ERROR. */
  int host_error;
  /* Zero when the option is one the core does not know: a set of it
   * succeeds and does nothing. */
  int known;
  /* After a set of a timeout, which the caller also keeps for itself. */
  int sets_send_timeout;
  int sets_receive_timeout;
  uint32_t timeout_ms;
} xe_net_option_note;

static INLINE uint32_t xe_net_option_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static INLINE void xe_net_option_put_be32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static INLINE int xe_net_option_host_error(void) {
#ifdef _WIN32
  return WSAGetLastError();
#else
  return errno;
#endif
}

static INLINE int xe_net_option_host_set(uint64_t socket, int level, int name,
    const void *value, unsigned size, xe_net_option_note *note) {
#ifdef _WIN32
  if (setsockopt((SOCKET)socket, level, name, (const char *)value,
          (int)size) == 0)
    return 0;
#else
  if (setsockopt((int)socket, level, name, value, (socklen_t)size) == 0)
    return 0;
#endif
  note->host_error = xe_net_option_host_error();
  return XE_NET_HOST_ERROR;
}

static INLINE int xe_net_option_host_get(uint64_t socket, int level, int name,
    void *value, unsigned size, xe_net_option_note *note) {
#ifdef _WIN32
  int length = (int)size;
  if (getsockopt((SOCKET)socket, level, name, (char *)value, &length) == 0)
    return 0;
#else
  socklen_t length = (socklen_t)size;
  if (getsockopt((int)socket, level, name, value, &length) == 0) return 0;
#endif
  note->host_error = xe_net_option_host_error();
  return XE_NET_HOST_ERROR;
}

/* The host's name for a socket-level option whose value is one int, or -1
 * when it is not one of those. */
static INLINE int xe_net_option_int_name(uint32_t level, uint32_t name,
    int *host_level) {
  *host_level = SOL_SOCKET;
  if (level == XE_NET_LEVEL_SOCKET) {
    switch (name) {
      case XE_NET_SO_REUSEADDR: return SO_REUSEADDR;
      case XE_NET_SO_KEEPALIVE: return SO_KEEPALIVE;
      case XE_NET_SO_BROADCAST: return SO_BROADCAST;
      case XE_NET_SO_SNDBUF: return SO_SNDBUF;
      case XE_NET_SO_RCVBUF: return SO_RCVBUF;
      default: return -1;
    }
  }
  if (level == XE_NET_LEVEL_TCP && name == XE_NET_TCP_NODELAY) {
    *host_level = IPPROTO_TCP;
    return TCP_NODELAY;
  }
  return -1;
}

/* A guest number: four bytes big-endian, or as Winsock also takes for a
 * flag, a single byte. */
static INLINE int xe_net_option_number(const uint8_t *value, uint32_t length,
    uint32_t *out) {
  if (!value || !length) return 0;
  *out = length >= 4 ? xe_net_option_be32(value) : value[0];
  return 1;
}

static INLINE int xe_net_option_set_linger(uint64_t socket, unsigned on,
    unsigned seconds, xe_net_option_note *note) {
  struct linger host;
  memset(&host, 0, sizeof(host));
#ifdef _WIN32
  host.l_onoff = (u_short)on;
  host.l_linger = (u_short)seconds;
#else
  host.l_onoff = (int)on;
  host.l_linger = (int)seconds;
#endif
  return xe_net_option_host_set(socket, SOL_SOCKET, SO_LINGER, &host,
      sizeof(host), note);
}

static INLINE int xe_net_option_get_linger(uint64_t socket, unsigned *on,
    unsigned *seconds, xe_net_option_note *note) {
  struct linger host;
  int result;
  memset(&host, 0, sizeof(host));
  result = xe_net_option_host_get(socket, SOL_SOCKET, SO_LINGER, &host,
      sizeof(host), note);
  *on = host.l_onoff ? 1u : 0u;
  *seconds = (unsigned)host.l_linger & 0xFFFFu;
  return result;
}

/* Sets a guest option on the host socket. Returns 0, one of the two error
 * codes above, or XE_NET_HOST_ERROR. */
static INLINE int xe_net_option_set(uint64_t socket, uint32_t level,
    uint32_t name, const uint8_t *value, uint32_t length,
    xe_net_option_note *note) {
  uint32_t number = 0;
  int host_level, host_name;
  memset(note, 0, sizeof(*note));
  note->known = 1;
  host_name = xe_net_option_int_name(level, name, &host_level);
  if (host_name >= 0) {
    int host_value;
    if (!xe_net_option_number(value, length, &number))
      return XE_NET_WSAEFAULT;
    host_value = (int)(number & 0x7FFFFFFFu);
    return xe_net_option_host_set(socket, host_level, host_name, &host_value,
        sizeof(host_value), note);
  }
  if (level == XE_NET_LEVEL_SOCKET) {
    switch (name) {
      case XE_NET_SO_LINGER:
        if (!value || length < 4) return XE_NET_WSAEFAULT;
        return xe_net_option_set_linger(socket,
            ((unsigned)value[0] << 8 | value[1]) ? 1u : 0u,
            (unsigned)value[2] << 8 | value[3], note);
      case XE_NET_SO_DONTLINGER: {
        /* Off when set; when cleared, on with the time it had. */
        unsigned on = 0, seconds = 0;
        int result;
        if (!xe_net_option_number(value, length, &number))
          return XE_NET_WSAEFAULT;
        result = xe_net_option_get_linger(socket, &on, &seconds, note);
        if (result) return result;
        return xe_net_option_set_linger(socket, number ? 0u : 1u, seconds,
            note);
      }
      case XE_NET_SO_EXCLUSIVEADDRUSE:
        if (!xe_net_option_number(value, length, &number))
          return XE_NET_WSAEFAULT;
#ifdef _WIN32
        {
          int host_value = number ? 1 : 0;
          return xe_net_option_host_set(socket, SOL_SOCKET,
              SO_EXCLUSIVEADDRUSE, &host_value, sizeof(host_value), note);
        }
#else
        /* What every other host does unasked. */
        return 0;
#endif
      case XE_NET_SO_SNDTIMEO:
      case XE_NET_SO_RCVTIMEO: {
        int receive = name == XE_NET_SO_RCVTIMEO;
        if (!value || length < 4) return XE_NET_WSAEFAULT;
        number = xe_net_option_be32(value);
        note->sets_send_timeout = !receive;
        note->sets_receive_timeout = receive;
        note->timeout_ms = number;
#ifdef _WIN32
        {
          DWORD host_value = (DWORD)number;
          return xe_net_option_host_set(socket, SOL_SOCKET,
              receive ? SO_RCVTIMEO : SO_SNDTIMEO, &host_value,
              sizeof(host_value), note);
        }
#else
        {
          struct timeval host_value;
          host_value.tv_sec = (long)(number / 1000u);
          host_value.tv_usec = (long)(number % 1000u) * 1000;
          return xe_net_option_host_set(socket, SOL_SOCKET,
              receive ? SO_RCVTIMEO : SO_SNDTIMEO, &host_value,
              sizeof(host_value), note);
        }
#endif
      }
      default:
        break;
    }
  }
  note->known = 0;
  return 0;
}

/* Reads a guest option into @value, of *@length bytes, and stores the bytes
 * written in *@length. The two timeouts are the caller's own, in
 * milliseconds, as it was told them by a set. Returns as the set does;
 * XE_NET_WSAENOPROTOOPT for an option the core does not know. */
static INLINE int xe_net_option_get(uint64_t socket, uint32_t level,
    uint32_t name, uint8_t *value, uint32_t *length,
    uint32_t send_timeout_ms, uint32_t receive_timeout_ms,
    xe_net_option_note *note) {
  uint32_t number = 0;
  int host_level, host_name, result = 0;
  memset(note, 0, sizeof(*note));
  note->known = 1;
  if (!value || !length || *length < 4) return XE_NET_WSAEFAULT;
  host_name = xe_net_option_int_name(level, name, &host_level);
  if (host_name < 0 && level == XE_NET_LEVEL_SOCKET) {
    if (name == XE_NET_SO_ERROR) host_name = SO_ERROR;
    if (name == XE_NET_SO_TYPE) host_name = SO_TYPE;
  }
  if (host_name >= 0) {
    int host_value = 0;
    result = xe_net_option_host_get(socket, host_level, host_name,
        &host_value, sizeof(host_value), note);
    number = (uint32_t)host_value;
  } else if (level == XE_NET_LEVEL_SOCKET && (name == XE_NET_SO_LINGER ||
             name == XE_NET_SO_DONTLINGER)) {
    unsigned on = 0, seconds = 0;
    result = xe_net_option_get_linger(socket, &on, &seconds, note);
    if (name == XE_NET_SO_LINGER) {
      if (result) return result;
      value[0] = 0;
      value[1] = (uint8_t)on;
      value[2] = (uint8_t)(seconds >> 8);
      value[3] = (uint8_t)seconds;
      *length = 4;
      return 0;
    }
    number = on ? 0u : 1u;
  } else if (level == XE_NET_LEVEL_SOCKET && name == XE_NET_SO_SNDTIMEO) {
    number = send_timeout_ms;
  } else if (level == XE_NET_LEVEL_SOCKET && name == XE_NET_SO_RCVTIMEO) {
    number = receive_timeout_ms;
  } else if (level == XE_NET_LEVEL_SOCKET &&
             name == XE_NET_SO_EXCLUSIVEADDRUSE) {
#ifdef _WIN32
    int host_value = 0;
    result = xe_net_option_host_get(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
        &host_value, sizeof(host_value), note);
    number = (uint32_t)host_value;
#else
    number = 1;
#endif
  } else {
    note->known = 0;
    return XE_NET_WSAENOPROTOOPT;
  }
  if (result) return result;
  xe_net_option_put_be32(value, number);
  *length = 4;
  return 0;
}

/* The guest's flags of a send or a receive as the host's. Winsock's numbers
 * past the first three are other flags elsewhere (0x8000, a partial message,
 * is "more to come" on Linux), and one the host has no word for is dropped. */
static INLINE int xe_net_message_flags(uint32_t flags) {
  int host = 0;
  if (flags & 0x1) host |= MSG_OOB;
  if (flags & 0x2) host |= MSG_PEEK;
  if (flags & 0x4) host |= MSG_DONTROUTE;
  if (flags & 0x8) host |= MSG_WAITALL;
  return host;
}

#endif /* XENIA_LIBRETRO_CORE_NET_OPTIONS_H_ */
