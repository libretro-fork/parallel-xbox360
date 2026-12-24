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

/* Writes the IPv4 address @address, its first number in the top byte, as
 * text into the @size bytes at @out, cut short to fit and always
 * terminated. Returns the text's whole length. */
static INLINE unsigned xe_net_address_text(uint32_t address, char *out,
    uint32_t size) {
  char text[16];
  unsigned length = 0, i, copied;
  int shift;
  for (shift = 24; shift >= 0; shift -= 8) {
    unsigned part = (address >> shift) & 0xFFu;
    if (part >= 100) text[length++] = (char)('0' + part / 100);
    if (part >= 10) text[length++] = (char)('0' + part / 10 % 10);
    text[length++] = (char)('0' + part % 10);
    if (shift) text[length++] = '.';
  }
  if (!size) return length;
  copied = length < size ? length : size - 1;
  for (i = 0; i < copied; ++i) out[i] = text[i];
  out[copied] = 0;
  return length;
}

/* A Winsock wait of @milliseconds as the kernel's: 100 ns units, negative for
 * a time from now. A positive one is a date, and long past. */
static INLINE uint64_t xe_net_wait_ticks(uint32_t milliseconds) {
  return (uint64_t)0 - (uint64_t)milliseconds * 10000u;
}

#endif /* XENIA_LIBRETRO_CORE_NET_BUFFERS_H_ */
