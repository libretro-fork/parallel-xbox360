/* libretro/core_net_select.h: guest socket sets with counts no set holds,
 * and, outside Windows, the wait on real sockets, some of them numbered
 * past what select() takes. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_net_select.h"

#ifndef _WIN32
#include <sys/resource.h>
#include <sys/socket.h>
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

static void guest_sets(void) {
  /* A set and what lies behind it in guest memory. */
  static uint8_t memory[XE_NET_SET_BYTES + 64];
  uint32_t handles[XE_NET_SET_MAX + 8];
  unsigned i, count;
  for (i = 0; i < XE_NET_SET_MAX + 8; ++i) handles[i] = 0xAAAAAAAAu;
  memset(memory, 0x55, sizeof(memory));

  /* Three handles. */
  xe_net_put_be32(memory, 3);
  xe_net_put_be32(memory + 4, 0xF8000010u);
  xe_net_put_be32(memory + 8, 0x00000044u);
  xe_net_put_be32(memory + 12, 0xF8000020u);
  count = xe_net_guest_set_read(memory, handles);
  CHECK(count == 3 && handles[0] == 0xF8000010u && handles[1] == 0x44u &&
        handles[2] == 0xF8000020u && handles[3] == 0xAAAAAAAAu);
  /* A handle of all ones ends the list. */
  xe_net_put_be32(memory + 8, 0xFFFFFFFFu);
  CHECK(xe_net_guest_set_read(memory, handles) == 1);
  /* None. */
  xe_net_put_be32(memory, 0);
  CHECK(xe_net_guest_set_read(memory, handles) == 0);

  /* A count past what a set holds reads a full set and no further: the
   * count used to be taken as it came, into an array of 64 on the stack. */
  for (i = 0; i < XE_NET_SET_MAX + 8; ++i) handles[i] = 0xAAAAAAAAu;
  for (i = 0; i < XE_NET_SET_MAX + 16; ++i)
    xe_net_put_be32(memory + 4 + 4 * i, 0xF8000000u + i * 4);
  xe_net_put_be32(memory, XE_NET_SET_MAX + 1);
  CHECK(xe_net_guest_set_read(memory, handles) == XE_NET_SET_MAX);
  xe_net_put_be32(memory, 0xFFFFFFFFu);
  CHECK(xe_net_guest_set_read(memory, handles) == XE_NET_SET_MAX);
  CHECK(handles[XE_NET_SET_MAX - 1] == 0xF8000000u + (XE_NET_SET_MAX - 1) * 4);
  CHECK(handles[XE_NET_SET_MAX] == 0xAAAAAAAAu);
  xe_net_put_be32(memory, XE_NET_SET_MAX);
  CHECK(xe_net_guest_set_read(memory, handles) == XE_NET_SET_MAX);

  /* Written back, and never more than a set. */
  memset(memory, 0x55, sizeof(memory));
  handles[0] = 0x11223344u;
  handles[1] = 0xF8000004u;
  xe_net_guest_set_write(memory, handles, 2);
  CHECK(xe_net_be32(memory) == 2 && memory[4] == 0x11 && memory[7] == 0x44 &&
        xe_net_be32(memory + 8) == 0xF8000004u && memory[12] == 0x55);
  xe_net_guest_set_write(memory, handles, 0);
  CHECK(xe_net_be32(memory) == 0 && memory[4] == 0x11);
  memset(memory, 0x55, sizeof(memory));
  xe_net_guest_set_write(memory, handles, XE_NET_SET_MAX + 8);
  CHECK(xe_net_be32(memory) == XE_NET_SET_MAX);
  CHECK(xe_net_be32(memory + XE_NET_SET_BYTES - 4) ==
        handles[XE_NET_SET_MAX - 1]);
  CHECK(memory[XE_NET_SET_BYTES] == 0x55);

  /* Bytes of an address for the caller's buffer. */
  CHECK(xe_net_address_bytes(0) == 0 && xe_net_address_bytes(2) == 2 &&
        xe_net_address_bytes(16) == 16 && xe_net_address_bytes(17) == 16 &&
        xe_net_address_bytes(0xFFFFFFFFu) == 16);
}

#ifndef _WIN32
static int past_select;

static void waits(void) {
  static xe_net_sets sets;
  int pair[2], high[2], i;
  struct rlimit limit;
  char byte = 'x';
  CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);

  /* Nothing to read yet, room to write. */
  memset(&sets, 0, sizeof(sets));
  sets.count[XE_NET_SET_READ] = 1;
  sets.socket[XE_NET_SET_READ][0] = (uint64_t)pair[0];
  sets.count[XE_NET_SET_WRITE] = 1;
  sets.socket[XE_NET_SET_WRITE][0] = (uint64_t)pair[0];
  sets.count[XE_NET_SET_EXCEPT] = 1;
  sets.socket[XE_NET_SET_EXCEPT][0] = (uint64_t)pair[0];
  CHECK(xe_net_sets_wait(&sets, 0) == 1);
  CHECK(!sets.ready[XE_NET_SET_READ][0] && sets.ready[XE_NET_SET_WRITE][0] &&
        !sets.ready[XE_NET_SET_EXCEPT][0]);

  /* A byte from the other end: readable, by a wait that could have gone on
   * much longer, and still so on the next look. */
  CHECK(write(pair[1], &byte, 1) == 1);
  sets.count[XE_NET_SET_WRITE] = 0;
  sets.count[XE_NET_SET_EXCEPT] = 0;
  CHECK(xe_net_sets_wait(&sets, 10000) == 1 && sets.ready[XE_NET_SET_READ][0]);
  CHECK(xe_net_sets_wait(&sets, -1) == 1 && sets.ready[XE_NET_SET_READ][0]);
  CHECK(read(pair[0], &byte, 1) == 1);
  /* Read again, nothing is ready and the wait runs out. */
  CHECK(xe_net_sets_wait(&sets, 20) == 0 && !sets.ready[XE_NET_SET_READ][0]);

  /* A socket that is gone waits on nothing; one beside it still counts. */
  sets.count[XE_NET_SET_READ] = 3;
  sets.socket[XE_NET_SET_READ][0] = XE_NET_NO_SOCKET;
  sets.socket[XE_NET_SET_READ][1] = (uint64_t)pair[0];
  sets.socket[XE_NET_SET_READ][2] = XE_NET_NO_SOCKET;
  CHECK(xe_net_sets_wait(&sets, 0) == 0);
  CHECK(write(pair[1], &byte, 1) == 1);
  CHECK(xe_net_sets_wait(&sets, 1000) == 1);
  CHECK(!sets.ready[XE_NET_SET_READ][0] && sets.ready[XE_NET_SET_READ][1] &&
        !sets.ready[XE_NET_SET_READ][2]);
  CHECK(read(pair[0], &byte, 1) == 1);
  /* Sets of nothing. */
  memset(&sets, 0, sizeof(sets));
  CHECK(xe_net_sets_wait(&sets, 0) == 0);
  /* A count past a set's size is cut to it. */
  sets.count[XE_NET_SET_READ] = XE_NET_SET_MAX + 100;
  for (i = 0; i < XE_NET_SET_MAX; ++i)
    sets.socket[XE_NET_SET_READ][i] = XE_NET_NO_SOCKET;
  CHECK(xe_net_sets_wait(&sets, 0) == 0);
  CHECK(sets.count[XE_NET_SET_READ] == XE_NET_SET_MAX);

  /* The other end closed: reading is ready, as select() has it. */
  close(pair[1]);
  memset(&sets, 0, sizeof(sets));
  sets.count[XE_NET_SET_READ] = 1;
  sets.socket[XE_NET_SET_READ][0] = (uint64_t)pair[0];
  CHECK(xe_net_sets_wait(&sets, 1000) == 1 && sets.ready[XE_NET_SET_READ][0]);
  close(pair[0]);

  /* Descriptors numbered past what select() takes, where the limit on
   * open files allows them. */
  if (getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur > 1300) {
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    high[0] = dup2(pair[0], 1200);
    high[1] = dup2(pair[1], 1201);
    CHECK(high[0] == 1200 && high[1] == 1201);
    memset(&sets, 0, sizeof(sets));
    sets.count[XE_NET_SET_READ] = 1;
    sets.socket[XE_NET_SET_READ][0] = 1200;
    sets.count[XE_NET_SET_WRITE] = 1;
    sets.socket[XE_NET_SET_WRITE][0] = 1201;
    CHECK(xe_net_sets_wait(&sets, 0) == 1 && sets.ready[XE_NET_SET_WRITE][0]);
    CHECK(write(1201, &byte, 1) == 1);
    CHECK(xe_net_sets_wait(&sets, 1000) == 2);
    CHECK(sets.ready[XE_NET_SET_READ][0] && sets.ready[XE_NET_SET_WRITE][0]);
    past_select = 1;
    close(1200);
    close(1201);
    close(pair[0]);
    close(pair[1]);
  }
}
#endif

int main(void) {
  guest_sets();
#ifndef _WIN32
  waits();
  if (failures) return 1;
  printf("PASS: guest socket sets held to their size, waits on sockets "
         "ready, idle, gone and closed%s\n",
         past_select ? ", and numbered past 1024"
                     : " (too few descriptors allowed to go past 1024)");
#else
  if (failures) return 1;
  printf("PASS: guest socket sets held to their size\n");
#endif
  return 0;
}
