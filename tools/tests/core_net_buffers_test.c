/* libretro/core_net_buffers.h: a guest's array of send buffers, with
 * lengths and counts that add up to more than any send takes. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_net_buffers.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

int main(void) {
  /* Twenty buffers; nothing behind them may be read. */
  static uint8_t buffers[20 * XE_NET_BUFFER_BYTES];
  uint32_t total = 77, i;
  for (i = 0; i < 20; ++i) {
    put32(buffers + i * 8, 100 + i);
    put32(buffers + i * 8 + 4, 0x40000000u + i * 0x1000);
  }
  CHECK(xe_net_buffer_length(buffers, 0) == 100);
  CHECK(xe_net_buffer_length(buffers, 19) == 119);
  CHECK(xe_net_buffer_address(buffers, 19) == 0x40013000u);

  /* 100 + 101 + ... + 119 is 2190. */
  CHECK(xe_net_buffers_total(buffers, 20, XE_NET_DATAGRAM_MAX, &total) &&
        total == 2190);
  CHECK(xe_net_buffers_total(buffers, 20, 2190, &total) && total == 2190);
  total = 77;
  CHECK(!xe_net_buffers_total(buffers, 20, 2189, &total) && total == 77);
  CHECK(xe_net_buffers_total(buffers, 0, 0, &total) && total == 0);
  CHECK(xe_net_buffers_total(buffers, 1, 100, &total) && total == 100);
  CHECK(!xe_net_buffers_total(buffers, 1, 99, &total));

  /* A sum that wraps 32 bits is still too much, not a small number. */
  put32(buffers, 0xFFFFFFF0u);
  put32(buffers + 8, 0x20);
  CHECK(!xe_net_buffers_total(buffers, 2, 0xFFFFFFFFu, &total));
  CHECK(!xe_net_buffers_total(buffers, 20, XE_NET_DATAGRAM_MAX, &total));
  put32(buffers + 8, 0x0F);
  CHECK(xe_net_buffers_total(buffers, 2, 0xFFFFFFFFu, &total) &&
        total == 0xFFFFFFFFu);

  /* A count of four billion stops at the buffer that passes the limit: the
   * third here, with only twenty to read. */
  put32(buffers, 30000);
  put32(buffers + 8, 30000);
  put32(buffers + 16, 30000);
  CHECK(!xe_net_buffers_total(buffers, 0xFFFFFFFFu, XE_NET_DATAGRAM_MAX,
                              &total));
  /* Exactly a full datagram, and one byte more. */
  put32(buffers + 16, XE_NET_DATAGRAM_MAX - 60000);
  CHECK(xe_net_buffers_total(buffers, 3, XE_NET_DATAGRAM_MAX, &total) &&
        total == 65507);
  put32(buffers + 16, XE_NET_DATAGRAM_MAX - 60000 + 1);
  CHECK(!xe_net_buffers_total(buffers, 3, XE_NET_DATAGRAM_MAX, &total));

  /* An address as text: whole, cut short and not at all. */
  {
    char text[17];
    memset(text, 'x', sizeof(text));
    CHECK(xe_net_address_text(0xFFFFFFFFu, text, 16) == 15);
    CHECK(!strcmp(text, "255.255.255.255") && text[16] == 'x');
    CHECK(xe_net_address_text(0x0A64000Bu, text, 0xFFFFFFFFu) == 11);
    CHECK(!strcmp(text, "10.100.0.11"));
    CHECK(xe_net_address_text(0x7F000001u, text, 4) == 9 &&
          !strcmp(text, "127"));
    text[0] = 'x';
    CHECK(xe_net_address_text(0x7F000001u, text, 0) == 9 && text[0] == 'x');
    CHECK(xe_net_address_text(0, text, 1) == 7 && !text[0]);
  }

  /* 20 ms, none, and the longest: all from now on. */
  CHECK(xe_net_wait_ticks(20) == (uint64_t)0 - 200000u);
  CHECK(xe_net_wait_ticks(0) == 0);
  CHECK(xe_net_wait_ticks(0xFFFFFFFEu) ==
        (uint64_t)0 - (uint64_t)0xFFFFFFFEu * 10000u);

  if (failures) return 1;
  printf("PASS: guest send buffers added up to a limit, with sums that wrap "
         "and counts past the array refused\n");
  return 0;
}
