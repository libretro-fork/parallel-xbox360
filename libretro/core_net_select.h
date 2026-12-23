#ifndef XENIA_LIBRETRO_CORE_NET_SELECT_H_
#define XENIA_LIBRETRO_CORE_NET_SELECT_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <poll.h>
#endif

#include <retro_inline.h>

/* The guest's select(): its three sets of sockets read out of guest memory
 * with their counts held to what a set holds, and the wait on the host's
 * sockets behind them.
 *
 * Outside Windows the wait is poll(), which takes any descriptor. select()
 * there is a bitmap of FD_SETSIZE descriptors that a larger one writes
 * past, and it needs the highest descriptor from its caller, which the
 * guest, written for Winsock, does not supply. */

/* A guest set is a big-endian count and this many big-endian handles. */
#define XE_NET_SET_MAX 64
#define XE_NET_SET_BYTES (4 + 4 * XE_NET_SET_MAX)

#define XE_NET_SET_READ 0
#define XE_NET_SET_WRITE 1
#define XE_NET_SET_EXCEPT 2

/* A host socket that is not there, which waits on nothing. */
#define XE_NET_NO_SOCKET (~(uint64_t)0)

static INLINE uint32_t xe_net_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static INLINE void xe_net_put_be32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

/* Reads a guest set's handles into @handles, room for XE_NET_SET_MAX, and
 * returns how many: the set's count, no more than a set holds, and less
 * when a handle of all ones ends the list early. */
static INLINE unsigned xe_net_guest_set_read(const uint8_t *guest_set,
    uint32_t *handles) {
  uint32_t count = xe_net_be32(guest_set);
  unsigned i;
  if (count > XE_NET_SET_MAX) count = XE_NET_SET_MAX;
  for (i = 0; i < count; ++i) {
    handles[i] = xe_net_be32(guest_set + 4 + 4 * i);
    if (handles[i] == 0xFFFFFFFFu) break;
  }
  return i;
}

/* Writes @count handles, at most XE_NET_SET_MAX, as a guest set. */
static INLINE void xe_net_guest_set_write(uint8_t *guest_set,
    const uint32_t *handles, unsigned count) {
  unsigned i;
  if (count > XE_NET_SET_MAX) count = XE_NET_SET_MAX;
  xe_net_put_be32(guest_set, count);
  for (i = 0; i < count; ++i)
    xe_net_put_be32(guest_set + 4 + 4 * i, handles[i]);
}

/* How many bytes of a 16-byte socket address go to a caller whose buffer
 * is @length bytes long. */
static INLINE unsigned xe_net_address_bytes(uint32_t length) {
  return length < 16 ? (unsigned)length : 16;
}

typedef struct xe_net_sets {
  /* For each of the three sets, the host sockets to wait on. */
  unsigned count[3];
  uint64_t socket[3][XE_NET_SET_MAX];
  /* Set by the wait: nonzero where the socket is ready for what its set
   * asks. */
  unsigned char ready[3][XE_NET_SET_MAX];
} xe_net_sets;

/* Waits until a socket is ready or @timeout_ms have passed; a negative
 * timeout waits without end and zero only looks. Returns how many entries
 * are ready, 0 after a timeout and -1 when the host call fails. */
static INLINE int xe_net_sets_wait(xe_net_sets *sets, int timeout_ms) {
  unsigned set, i;
  int result, ready = 0;
#ifdef _WIN32
  fd_set native[3];
  struct timeval timeout;
  int used[3];
  for (set = 0; set < 3; ++set) {
    FD_ZERO(&native[set]);
    used[set] = 0;
    if (sets->count[set] > XE_NET_SET_MAX) sets->count[set] = XE_NET_SET_MAX;
    for (i = 0; i < sets->count[set]; ++i) {
      sets->ready[set][i] = 0;
      if (sets->socket[set][i] == XE_NET_NO_SOCKET) continue;
      FD_SET((SOCKET)sets->socket[set][i], &native[set]);
      used[set] = 1;
    }
  }
  timeout.tv_sec = timeout_ms / 1000;
  timeout.tv_usec = (timeout_ms % 1000) * 1000;
  /* Winsock refuses a select of no sockets at all. */
  if (!used[0] && !used[1] && !used[2]) return 0;
  result = select(0, used[0] ? &native[0] : NULL, used[1] ? &native[1] : NULL,
      used[2] ? &native[2] : NULL, timeout_ms < 0 ? NULL : &timeout);
  if (result < 0) return -1;
  for (set = 0; set < 3; ++set) {
    for (i = 0; i < sets->count[set]; ++i) {
      if (sets->socket[set][i] == XE_NET_NO_SOCKET) continue;
      if (FD_ISSET((SOCKET)sets->socket[set][i], &native[set])) {
        sets->ready[set][i] = 1;
        ++ready;
      }
    }
  }
#else
  struct pollfd fds[3 * XE_NET_SET_MAX];
  unsigned used = 0;
  for (set = 0; set < 3; ++set) {
    if (sets->count[set] > XE_NET_SET_MAX) sets->count[set] = XE_NET_SET_MAX;
    for (i = 0; i < sets->count[set]; ++i, ++used) {
      uint64_t handle = sets->socket[set][i];
      sets->ready[set][i] = 0;
      /* poll() passes over a negative descriptor. */
      fds[used].fd = handle > 0x7FFFFFFFu ? -1 : (int)handle;
      fds[used].events = (short)(set == XE_NET_SET_READ ? POLLIN
          : set == XE_NET_SET_WRITE ? POLLOUT : POLLPRI);
      fds[used].revents = 0;
    }
  }
  result = poll(fds, used, timeout_ms < 0 ? -1 : timeout_ms);
  if (result < 0) return -1;
  used = 0;
  for (set = 0; set < 3; ++set) {
    for (i = 0; i < sets->count[set]; ++i, ++used) {
      /* What select() reports: a closed or failed socket reads as ready,
       * and a failed one writes as ready. */
      short wanted = (short)(set == XE_NET_SET_READ
          ? (POLLIN | POLLHUP | POLLERR)
          : set == XE_NET_SET_WRITE ? (POLLOUT | POLLERR) : POLLPRI);
      if (fds[used].fd >= 0 && (fds[used].revents & wanted)) {
        sets->ready[set][i] = 1;
        ++ready;
      }
    }
  }
#endif
  return ready;
}

#endif /* XENIA_LIBRETRO_CORE_NET_SELECT_H_ */
