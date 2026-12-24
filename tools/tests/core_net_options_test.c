/* libretro/core_net_options.h: guest socket options set on real sockets
 * and read back from the host, outside Windows. On Windows the header is
 * compiled and nothing is run. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_net_options.h"

#ifndef _WIN32
#include <unistd.h>
#endif

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

#ifndef _WIN32
static int host_int(int fd, int level, int name) {
  int value = -1;
  socklen_t length = sizeof(value);
  if (getsockopt(fd, level, name, &value, &length) != 0) return -2;
  return value;
}

static void be32(uint8_t *p, uint32_t v) { xe_net_option_put_be32(p, v); }

static void options(void) {
  xe_net_option_note note;
  uint8_t value[8];
  uint32_t length;
  struct linger lingering;
  struct timeval timeout;
  socklen_t host_length;
  int udp = socket(AF_INET, SOCK_DGRAM, 0);
  int tcp = socket(AF_INET, SOCK_STREAM, 0);
  int size;
  CHECK(udp >= 0 && tcp >= 0);

  /* A buffer size of 65536 arrives as 00 01 00 00. Given to the host as
   * those bytes it is 256. */
  be32(value, 65536);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_RCVBUF, value, 4, &note) == 0);
  CHECK(note.known);
  size = host_int(udp, SOL_SOCKET, SO_RCVBUF);
  CHECK(size >= 65536);
  /* Read back as the host has it, big-endian. */
  length = 8;
  memset(value, 0xEE, sizeof(value));
  CHECK(xe_net_option_get((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_RCVBUF, value, &length, 0, 0,
                          &note) == 0);
  CHECK(length == 4 && xe_net_option_be32(value) == (uint32_t)size &&
        value[4] == 0xEE);

  /* Flags, as four bytes and as Winsock's single byte. */
  be32(value, 1);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_BROADCAST, value, 4, &note) == 0);
  CHECK(host_int(udp, SOL_SOCKET, SO_BROADCAST) != 0);
  be32(value, 0);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_BROADCAST, value, 4, &note) == 0);
  CHECK(host_int(udp, SOL_SOCKET, SO_BROADCAST) == 0);
  value[0] = 1;
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_BROADCAST, value, 1, &note) == 0);
  CHECK(host_int(udp, SOL_SOCKET, SO_BROADCAST) != 0);
  length = 4;
  CHECK(xe_net_option_get((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_BROADCAST, value, &length, 0, 0,
                          &note) == 0);
  CHECK(xe_net_option_be32(value) != 0);
  /* Winsock's keep-alive is option 8, which on Linux is the receive
   * buffer's size. */
  be32(value, 1);
  size = host_int(tcp, SOL_SOCKET, SO_RCVBUF);
  CHECK(xe_net_option_set((uint64_t)tcp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_KEEPALIVE, value, 4, &note) == 0);
  CHECK(host_int(tcp, SOL_SOCKET, SO_KEEPALIVE) != 0);
  CHECK(host_int(tcp, SOL_SOCKET, SO_RCVBUF) == size);
  CHECK(xe_net_option_set((uint64_t)tcp, XE_NET_LEVEL_TCP,
                          XE_NET_TCP_NODELAY, value, 4, &note) == 0);
  CHECK(host_int(tcp, IPPROTO_TCP, TCP_NODELAY) != 0);

  /* Linger: on, five seconds, in two 16-bit fields. */
  value[0] = 0;
  value[1] = 1;
  value[2] = 0;
  value[3] = 5;
  CHECK(xe_net_option_set((uint64_t)tcp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_LINGER, value, 4, &note) == 0);
  host_length = sizeof(lingering);
  CHECK(getsockopt(tcp, SOL_SOCKET, SO_LINGER, &lingering, &host_length) == 0);
  CHECK(lingering.l_onoff && lingering.l_linger == 5);
  memset(value, 0xEE, sizeof(value));
  length = 4;
  CHECK(xe_net_option_get((uint64_t)tcp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_LINGER, value, &length, 0, 0,
                          &note) == 0);
  CHECK(value[0] == 0 && value[1] == 1 && value[2] == 0 && value[3] == 5);
  /* Winsock's other spelling: set, lingering is off and keeps its time. */
  be32(value, 1);
  CHECK(xe_net_option_set((uint64_t)tcp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_DONTLINGER, value, 4, &note) == 0);
  host_length = sizeof(lingering);
  CHECK(getsockopt(tcp, SOL_SOCKET, SO_LINGER, &lingering, &host_length) == 0);
  CHECK(!lingering.l_onoff && lingering.l_linger == 5);
  length = 4;
  CHECK(xe_net_option_get((uint64_t)tcp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_DONTLINGER, value, &length, 0, 0,
                          &note) == 0);
  CHECK(xe_net_option_be32(value) == 1);

  /* A timeout of 1500 ms: a timeval to this host, and noted for the
   * caller, who answers a later read. */
  be32(value, 1500);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_RCVTIMEO, value, 4, &note) == 0);
  CHECK(note.sets_receive_timeout && !note.sets_send_timeout &&
        note.timeout_ms == 1500);
  host_length = sizeof(timeout);
  CHECK(getsockopt(udp, SOL_SOCKET, SO_RCVTIMEO, &timeout, &host_length) == 0);
  CHECK(timeout.tv_sec == 1 && timeout.tv_usec >= 496000 &&
        timeout.tv_usec <= 504000);
  be32(value, 250);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_SNDTIMEO, value, 4, &note) == 0);
  CHECK(note.sets_send_timeout && !note.sets_receive_timeout &&
        note.timeout_ms == 250);
  length = 4;
  CHECK(xe_net_option_get((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_RCVTIMEO, value, &length, 250, 1500,
                          &note) == 0);
  CHECK(xe_net_option_be32(value) == 1500);
  CHECK(xe_net_option_get((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_SNDTIMEO, value, &length, 250, 1500,
                          &note) == 0);
  CHECK(xe_net_option_be32(value) == 250);

  /* The socket's kind, by numbers both sides share. */
  length = 4;
  CHECK(xe_net_option_get((uint64_t)udp, XE_NET_LEVEL_SOCKET, XE_NET_SO_TYPE,
                          value, &length, 0, 0, &note) == 0);
  CHECK(xe_net_option_be32(value) == 2);
  CHECK(xe_net_option_get((uint64_t)tcp, XE_NET_LEVEL_SOCKET, XE_NET_SO_TYPE,
                          value, &length, 0, 0, &note) == 0);
  CHECK(xe_net_option_be32(value) == 1);
  CHECK(xe_net_option_get((uint64_t)tcp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_ERROR, value, &length, 0, 0,
                          &note) == 0);
  CHECK(xe_net_option_be32(value) == 0);

  /* An option the core does not know: set, nothing reaches the host, and
   * that is not an error; read, it is one. */
  be32(value, 1);
  size = host_int(udp, SOL_SOCKET, SO_SNDBUF);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET, 0x4321u, value,
                          4, &note) == 0);
  CHECK(!note.known);
  CHECK(xe_net_option_set((uint64_t)udp, 0x1234u, XE_NET_SO_SNDBUF, value, 4,
                          &note) == 0);
  CHECK(!note.known && host_int(udp, SOL_SOCKET, SO_SNDBUF) == size);
  length = 4;
  CHECK(xe_net_option_get((uint64_t)udp, XE_NET_LEVEL_SOCKET, 0x4321u, value,
                          &length, 0, 0, &note) == XE_NET_WSAENOPROTOOPT);

  /* Too little room, or none. */
  be32(value, 1);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_BROADCAST, value, 0, &note) ==
        XE_NET_WSAEFAULT);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_BROADCAST, NULL, 4, &note) ==
        XE_NET_WSAEFAULT);
  CHECK(xe_net_option_set((uint64_t)tcp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_LINGER, value, 3, &note) ==
        XE_NET_WSAEFAULT);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_RCVTIMEO, value, 2, &note) ==
        XE_NET_WSAEFAULT);
  length = 3;
  CHECK(xe_net_option_get((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_RCVBUF, value, &length, 0, 0, &note) ==
        XE_NET_WSAEFAULT);
  CHECK(xe_net_option_get((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_RCVBUF, value, NULL, 0, 0, &note) ==
        XE_NET_WSAEFAULT);

  /* A socket the host does not have: its error comes back in the note. */
  close(udp);
  be32(value, 1);
  CHECK(xe_net_option_set((uint64_t)udp, XE_NET_LEVEL_SOCKET,
                          XE_NET_SO_BROADCAST, value, 4, &note) ==
        XE_NET_HOST_ERROR);
  CHECK(note.host_error == EBADF);
  close(tcp);
}
#endif

static void flags(void) {
  CHECK(xe_net_message_flags(0) == 0);
  CHECK(xe_net_message_flags(0x1) == MSG_OOB);
  CHECK(xe_net_message_flags(0x2) == MSG_PEEK);
  CHECK(xe_net_message_flags(0x4) == MSG_DONTROUTE);
  CHECK(xe_net_message_flags(0x8) == MSG_WAITALL);
  /* Winsock's partial message and interrupt flags are nothing here. */
  CHECK(xe_net_message_flags(0x8000 | 0x10 | 0x2) == MSG_PEEK);
}

int main(void) {
  flags();
#ifndef _WIN32
  options();
  if (failures) return 1;
  printf("PASS: guest socket options reach the host in its own shapes and "
         "come back in the guest's\n");
#else
  printf("PASS: guest socket options compiled for Winsock (not run)\n");
#endif
  return failures ? 1 : 0;
}
