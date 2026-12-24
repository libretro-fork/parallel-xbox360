/* Packets, frames and a title's audio buffers (libretro/core_xma_scan.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_xma_scan.h"

#define CHECK(x) do { if (!(x)) { \
  fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static uint8_t packets[4 * XE_XMA_PACKET_BYTES];

static void put(uint8_t *data, uint32_t *at, uint32_t value, unsigned count) {
  while (count--) {
    uint8_t mask = (uint8_t)(0x80 >> (*at & 7));
    if ((value >> count) & 1) data[*at >> 3] |= mask;
    else data[*at >> 3] &= (uint8_t)~mask;
    ++*at;
  }
}

static void header(uint8_t *packet, unsigned frames, uint32_t first,
    unsigned kind, unsigned skip) {
  first -= XE_XMA_PACKET_HEADER_BITS;
  packet[0] = (uint8_t)(frames << 2 | first >> 13);
  packet[1] = (uint8_t)(first >> 5);
  packet[2] = (uint8_t)((first & 31) << 3 | kind);
  packet[3] = (uint8_t)skip;
}

/* A frame of @size bits at @at, whose last bit says whether one follows. */
static uint32_t frame(uint8_t *packet, uint32_t at, uint32_t size, int more) {
  uint32_t end = at + size - 1;
  put(packet, &at, size, XE_XMA_LENGTH_BITS);
  if (end < XE_XMA_PACKET_BITS) put(packet, &end, more ? 1 : 0, 1);
  return at - XE_XMA_LENGTH_BITS + size;
}

static void test_headers(void) {
  uint8_t *p = packets;
  uint32_t first;
  for (first = 32; first < 0x7FFF + 32; ++first) {
    header(p, 63, first, 1, 200);
    CHECK(xe_xma_packet_first_frame(p) == first);
    CHECK(xe_xma_packet_frames(p) == 63 && xe_xma_packet_skip(p) == 200);
    CHECK(xe_xma_packet_is_xma2(p));
  }
  header(p, 0, 32, 0, 0);
  CHECK(!xe_xma_packet_is_xma2(p));
}

static void test_find(void) {
  uint8_t *p = packets;
  xe_xma_frame_info info;
  uint32_t a, b, c;
  int split;
  memset(packets, 0, sizeof(packets));
  header(p, 0, 100, 0, 0);
  a = 100;
  b = frame(p, a, 500, 1);
  c = frame(p, b, 700, 1);
  frame(p, c, XE_XMA_PACKET_BITS - c + 90, 1); /* runs into the next */
  xe_xma_frame_find(&info, p, b);
  CHECK(info.count == 3 && info.index == 1 && info.size == 700);
  CHECK(info.offset == b && !xe_xma_frame_is_last(&info));
  xe_xma_frame_find(&info, p, c);
  CHECK(info.index == 2 && xe_xma_frame_is_last(&info));
  CHECK(info.size == XE_XMA_PACKET_BITS - c + 90);
  /* One bit early: the frame meant is told. */
  xe_xma_frame_find(&info, p, b - 1);
  CHECK(!info.size && info.offset == b);
  /* The end of a frame from another packet. */
  xe_xma_frame_find(&info, p, 32);
  CHECK(info.size == 68 && !info.index && info.offset == 32);
  /* An XMA2 header that counts one more, and one fewer. */
  header(p, 4, 100, 1, 0);
  xe_xma_frame_find(&info, p, c);
  CHECK(info.count == 4 && info.declared == 4 && !xe_xma_frame_is_last(&info));
  header(p, 2, 100, 1, 0);
  xe_xma_frame_find(&info, p, c);
  CHECK(info.count == 3 && info.declared == 2);

  header(p, 0, 100, 0, 0);
  CHECK(xe_xma_frame_index(p, a) == 0 && xe_xma_frame_index(p, b) == 1);
  CHECK(xe_xma_frame_index(p, c) == 2 && xe_xma_frame_index(p, b + 1) == -1);
  CHECK(xe_xma_frame_count(p, 0, &split) == 3 && split);
  CHECK(xe_xma_frame_after(p, a) == b && xe_xma_frame_after(p, b) == c);
  CHECK(!xe_xma_frame_after(p, c));
  CHECK(!xe_xma_frame_after(p, XE_XMA_PACKET_BITS - 3));

  /* A length the end of the packet cuts: 6 bits are left for it. */
  memset(packets, 0, sizeof(packets));
  header(p, 0, 32, 0, 0);
  a = frame(p, 32, XE_XMA_PACKET_BITS - 32 - 6, 1);
  CHECK(a == XE_XMA_PACKET_BITS - 6);
  xe_xma_frame_find(&info, p, a);
  CHECK(info.count == 2 && info.index == 1 && !info.size);
  CHECK(xe_xma_frame_count(p, 0, &split) == 1 && !split);
  CHECK(xe_xma_frame_count(p, 1, &split) == 2 && split);

  /* A frame that ends with the packet has no next one in it, whatever its
   * last bit says. */
  a = frame(p, 32, XE_XMA_PACKET_BITS - 32, 1);
  CHECK(a == XE_XMA_PACKET_BITS);
  xe_xma_frame_find(&info, p, 32);
  CHECK(info.count == 1 && info.size == XE_XMA_PACKET_BITS - 32);
  CHECK(!xe_xma_frame_after(p, 32));
  CHECK(xe_xma_frame_count(p, 0, &split) == 1 && !split);

  /* No frame: the first is past the end, or is marked as none. */
  header(p, 0, 0x7FFF + 31, 0, 0);
  xe_xma_frame_find(&info, p, 5000);
  CHECK(!info.count && xe_xma_frame_is_last(&info));
  CHECK(xe_xma_frame_index(p, 5000) == -1);
  CHECK(!xe_xma_frame_count(p, 0, &split) && !split);
  header(p, 0, 32, 0, 0);
  a = 32;
  put(p, &a, XE_XMA_LENGTH_NONE, 15);
  xe_xma_frame_find(&info, p, 32);
  CHECK(!info.count);
}

static void test_noise(void) {
  /* Any packet at all, in a block of its own size for the sanitizer. */
  uint8_t *p = (uint8_t *)malloc(XE_XMA_PACKET_BYTES);
  xe_xma_frame_info info;
  uint32_t seed = 1, i, n, at, next;
  int split;
  CHECK(p != NULL);
  for (n = 0; n < 3000; ++n) {
    for (i = 0; i < XE_XMA_PACKET_BYTES; ++i) {
      seed = seed * 1103515245u + 12345u;
      p[i] = (uint8_t)(n % 3 ? seed >> 16 : seed >> 16 & seed >> 20 & 0x11);
    }
    at = (seed >> 8) % (XE_XMA_PACKET_BITS + 40);
    xe_xma_frame_find(&info, p, at);
    CHECK(info.count <= XE_XMA_PACKET_BITS);
    xe_xma_frame_index(p, at);
    CHECK(xe_xma_frame_count(p, (int)(n & 1), &split) >= 0);
    next = xe_xma_frame_after(p, at);
    CHECK(!next || (next > at && next < XE_XMA_PACKET_BITS));
    next = xe_xma_next_frame_offset(p, 0, 1);
    CHECK(next >= 32 && next < XE_XMA_PACKET_BITS);
  }
  free(p);
}

static void test_next(void) {
  uint8_t *p = packets;
  memset(packets, 0, sizeof(packets));
  header(p, 0, 0x7000, 0, 1);
  header(p + 2048, 0, 50, 0, 0);
  header(p + 2 * 2048, 0, 77, 0, 0);
  header(p + 3 * 2048, 0, 0x7000, 0, 0);
  /* Packet 0 has none: packet 1 is another sub-stream's. */
  CHECK(xe_xma_next_frame_offset(p, 0, 4) == 2 * XE_XMA_PACKET_BITS + 77);
  CHECK(xe_xma_next_frame_offset(p, 1, 4) == XE_XMA_PACKET_BITS + 50);
  CHECK(xe_xma_next_frame_offset(p, 0, 2) == 32);
  CHECK(xe_xma_next_frame_offset(p, 3, 4) == 32);
  CHECK(xe_xma_next_frame_offset(p, 4, 4) == 32);
  p[3] = XE_XMA_SKIP_ALL;
  CHECK(xe_xma_next_frame_offset(p, 0, 4) == 32);
  CHECK(xe_xma_packet_at(4, 0) == 0 && xe_xma_packet_at(4, 16384) == 1);
  CHECK(xe_xma_packet_at(4, 4 * 16384 - 1) == 3);
  CHECK(xe_xma_packet_at(4, 4 * 16384) == -1 && xe_xma_packet_at(0, 0) == -1);
}

static void test_buffers(void) {
  uint8_t memory[1];
  xe_ring_buffer ring;
  CHECK(xe_xma_input_packets(0, 4095) == 4095);
  CHECK(xe_xma_input_packets(0x1FFFF800, 4095) == 1);
  CHECK(xe_xma_input_packets(0x1FFFF801, 4095) == 0);
  CHECK(xe_xma_input_packets(0xBFFFF000, 4095) == 2); /* the same memory */
  CHECK(xe_xma_input_packets(0x1FFFF000, 1) == 1);
  /* No room at all: the offsets were taken modulo it. */
  CHECK(!xe_xma_output_ring(&ring, memory, 0, 0, 0, 0));
  CHECK(!xe_xma_output_ring(&ring, memory, 0x1FFFFF00, 2, 0, 0));
  CHECK(xe_xma_output_ring(&ring, memory, 0x1FFFFF00, 1, 0, 0));
  CHECK(xe_xma_output_ring(&ring, memory, 0, 6, 7, 31));
  CHECK(ring.buffer == memory && ring.capacity == 6 * 256);
  CHECK(ring.read_offset == 256 && ring.write_offset == 256);
}

static void test_silence(void) {
  uint32_t rounds = 0;
  CHECK(!xe_xma_loop_is_silent(&rounds, 0, 0));
  CHECK(!xe_xma_loop_is_silent(&rounds, 1, 0));
  CHECK(!xe_xma_loop_is_silent(&rounds, 1, 0));
  CHECK(!xe_xma_loop_is_silent(&rounds, 1, 256)); /* sound after all */
  CHECK(!xe_xma_loop_is_silent(&rounds, 1, 0));
  CHECK(!xe_xma_loop_is_silent(&rounds, 1, 0));
  CHECK(xe_xma_loop_is_silent(&rounds, 1, 0));
}

int main(void) {
  test_headers();
  test_find();
  test_noise();
  test_next();
  test_buffers();
  test_silence();
  puts("PASS: XMA packet headers, frames, sub-streams and buffer bounds");
  return 0;
}
