#ifndef XENIA_LIBRETRO_CORE_NET_BUFFERS_H_
#define XENIA_LIBRETRO_CORE_NET_BUFFERS_H_

#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

/* The array of buffers a guest hands to a gathered send: for each buffer a
 * big-endian length and a big-endian guest address, eight bytes in all. How
 * many there are and how long each is are the guest's numbers. */

#define XE_NET_BUFFER_BYTES 8

/* The most a UDP datagram over IPv4 carries: 65535 less the IP and UDP
 * headers. A longer one is refused with WSAEMSGSIZE, 10040. */
#define XE_NET_DATAGRAM_MAX 65507u

static INLINE uint32_t xe_net_buffer_length(const uint8_t *buffers,
    uint32_t index) {
  const uint8_t *p = buffers + (size_t)index * XE_NET_BUFFER_BYTES;
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static INLINE uint32_t xe_net_buffer_address(const uint8_t *buffers,
    uint32_t index) {
  const uint8_t *p = buffers + (size_t)index * XE_NET_BUFFER_BYTES + 4;
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Adds up the lengths of @count buffers into *@out_total. Returns 0, with
 * nothing stored, as soon as the sum passes @limit: no later buffer is read,
 * so the count alone cannot make this long or the sum wrap. */
static INLINE int xe_net_buffers_total(const uint8_t *buffers, uint32_t count,
    uint32_t limit, uint32_t *out_total) {
  uint32_t total = 0, i;
  for (i = 0; i < count; ++i) {
    uint32_t length = xe_net_buffer_length(buffers, i);
    if (length > limit - total) return 0;
    total += length;
  }
  *out_total = total;
  return 1;
}

#endif /* XENIA_LIBRETRO_CORE_NET_BUFFERS_H_ */
