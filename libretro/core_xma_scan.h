/* Where frames begin in XMA packets, and how much of a title's input and
 * output buffers can be used. MSVC C89. */
#ifndef XE_CORE_XMA_SCAN_H
#define XE_CORE_XMA_SCAN_H

#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

#include "libretro/core_bit_stream.h"
#include "libretro/core_ring_buffer.h"

/* A packet is 2 KB: four header bytes, then the frames of one sub-stream
 * back to back. A frame begins with its own length in bits (15 of them)
 * and ends with a bit saying whether another follows; the last one may run
 * into the sub-stream's next packet. Every length and offset here is the
 * title's data. */
enum {
  XE_XMA_PACKET_BYTES = 2048,
  XE_XMA_PACKET_BITS = 2048 * 8,
  XE_XMA_PACKET_HEADER_BITS = 32,
  XE_XMA_LENGTH_BITS = 15,
  XE_XMA_LENGTH_NONE = 0x7FFF, /* no frame here */
  XE_XMA_SKIP_ALL = 0xFF,      /* no frame begins in this packet */
  XE_XMA_BLOCK_BYTES = 256,    /* of output */
  XE_XMA_PHYSICAL_BYTES = 0x20000000
};

/* Frames that begin in the packet, as an XMA2 encoder counted them. */
static INLINE uint32_t xe_xma_packet_frames(const uint8_t *packet) {
  return packet[0] >> 2;
}

static INLINE int xe_xma_packet_is_xma2(const uint8_t *packet) {
  return (packet[2] & 7) == 1;
}

/* Packets of other sub-streams before this one's next. */
static INLINE uint32_t xe_xma_packet_skip(const uint8_t *packet) {
  return packet[3];
}

/* The bit, from the start of the packet, where its first frame begins: past
 * the end when none does. */
static INLINE uint32_t xe_xma_packet_first_frame(const uint8_t *packet) {
  return (((uint32_t)packet[0] & 3) << 13 | (uint32_t)packet[1] << 5 |
          packet[2] >> 3) + XE_XMA_PACKET_HEADER_BITS;
}

/* The whole packets of a buffer of @count at @address that lie in physical
 * memory. */
static INLINE uint32_t xe_xma_input_packets(uint32_t address, uint32_t count) {
  uint32_t fit = (XE_XMA_PHYSICAL_BYTES -
                  (address & (XE_XMA_PHYSICAL_BYTES - 1))) /
                 XE_XMA_PACKET_BYTES;
  return count < fit ? count : fit;
}

/* The packet @bit is in, or -1 past the @count packets. */
static INLINE int32_t xe_xma_packet_at(uint32_t count, size_t bit) {
  size_t packet = bit / XE_XMA_PACKET_BITS;
  return packet < count ? (int32_t)packet : -1;
}

/* The ring of @blocks at @address the decoder writes, whose memory starts
 * at @physical. False when it has no room at all, or does not lie in
 * physical memory. An offset past its end wraps, as the blocks do. */
static INLINE int xe_xma_output_ring(xe_ring_buffer *ring, uint8_t *physical,
    uint32_t address, uint32_t blocks, uint32_t read, uint32_t write) {
  uint32_t bytes = blocks * XE_XMA_BLOCK_BYTES;
  address &= XE_XMA_PHYSICAL_BYTES - 1;
  if (!blocks || bytes > XE_XMA_PHYSICAL_BYTES - address) return 0;
  xe_ring_init(ring, physical + address, bytes);
  ring->read_offset = read % blocks * XE_XMA_BLOCK_BYTES;
  ring->write_offset = write % blocks * XE_XMA_BLOCK_BYTES;
  return 1;
}

/* A frame of a packet, looked up by where it begins. */
typedef struct xe_xma_frame_info {
  uint32_t count;    /* frames that begin in the packet */
  uint32_t declared; /* the same as its header has it, XMA2 only, else count */
  uint32_t index;    /* of the frame */
  uint32_t size;     /* in bits; 0 when its length runs into the next packet */
  uint32_t offset;   /* of the first frame at or after the one asked for */
} xe_xma_frame_info;

static INLINE int xe_xma_frame_is_last(const xe_xma_frame_info *info) {
  return !info->count || info->index == info->count - 1;
}

static INLINE void xe_xma_frame_find(xe_xma_frame_info *info,
    const uint8_t *packet, uint32_t offset) {
  xe_bit_stream stream;
  uint32_t first = xe_xma_packet_first_frame(packet);
  uint32_t at, size;
  int resolved = 0;
  info->count = info->index = info->size = 0;
  info->offset = offset;
  xe_bit_stream_init(&stream, (uint8_t *)packet, XE_XMA_PACKET_BITS);
  xe_bit_stream_set_offset(&stream, first);
  if (offset < first) {
    /* The end of a frame that began in another packet. */
    info->size = first - offset;
    resolved = 1;
  }
  for (;;) {
    at = (uint32_t)stream.offset_bits;
    if (at >= XE_XMA_PACKET_BITS) break;
    /* A length the packet's end cuts: the frame counts, or the one before
     * it is taken for the last and this one is lost. */
    size = 0;
    if (xe_bit_stream_remaining(&stream) >= XE_XMA_LENGTH_BITS) {
      size = (uint32_t)xe_bit_stream_peek(&stream, XE_XMA_LENGTH_BITS);
      if (!size || size == XE_XMA_LENGTH_NONE) break;
    }
    if (!resolved && at >= offset) {
      resolved = 1;
      info->offset = at;
    }
    if (at == offset) {
      info->index = info->count;
      info->size = size;
    }
    ++info->count;
    if (!size || size > xe_bit_stream_remaining(&stream)) break;
    xe_bit_stream_advance(&stream, size - 1);
    if (!xe_bit_stream_read(&stream, 1)) break;
  }
  info->declared = info->count;
  if (xe_xma_packet_is_xma2(packet)) {
    info->declared = xe_xma_packet_frames(packet);
    if (info->declared > info->count) {
      if (!info->size) info->index = info->count;
      info->count = info->declared;
    }
  }
}

/* The bit, from the start of @input, of the first frame that begins in
 * packet @index or a later one of its sub-stream. The first bit after a
 * packet header, where no frame of a later packet can be, when none does
 * in the @count packets. */
static INLINE uint32_t xe_xma_next_frame_offset(const uint8_t *input,
    uint32_t index, uint32_t count) {
  while (index < count) {
    const uint8_t *packet = input + (size_t)index * XE_XMA_PACKET_BYTES;
    uint32_t first = xe_xma_packet_first_frame(packet);
    uint32_t skip = xe_xma_packet_skip(packet);
    if (first <= XE_XMA_PACKET_BITS - XE_XMA_PACKET_HEADER_BITS)
      return index * XE_XMA_PACKET_BITS + first;
    if (skip == XE_XMA_SKIP_ALL) break;
    index += skip + 1;
  }
  return XE_XMA_PACKET_HEADER_BITS;
}

/* Counts the times an endless loop went round with nothing written, and
 * says when to stop: the same frames failed the last time too, and will
 * again. */
static INLINE int xe_xma_loop_is_silent(uint32_t *rounds, int looped,
    uint32_t written) {
  if (written) *rounds = 0;
  else if (looped) ++*rounds;
  return *rounds > 2;
}

/* The three below read a packet as the older decoders do: a frame that does
 * not end in the packet is its last whatever its length. */

/* Steps over the frame @stream is at. False when it is the last. */
static INLINE int xe_xma_frame_step(xe_bit_stream *stream) {
  uint32_t size = (uint32_t)xe_bit_stream_read(stream, XE_XMA_LENGTH_BITS);
  if (size < XE_XMA_LENGTH_BITS || size == XE_XMA_LENGTH_NONE ||
      size - XE_XMA_LENGTH_BITS > xe_bit_stream_remaining(stream))
    return 0;
  if (size == XE_XMA_LENGTH_BITS) --stream->offset_bits;
  else xe_bit_stream_advance(stream, size - XE_XMA_LENGTH_BITS - 1);
  return xe_bit_stream_read(stream, 1) != 0;
}

/* The index of the frame that begins at @offset of the packet, or -1. */
static INLINE int32_t xe_xma_frame_index(const uint8_t *packet,
    uint32_t offset) {
  xe_bit_stream stream;
  uint32_t first = xe_xma_packet_first_frame(packet);
  int32_t index = 0;
  if (first > XE_XMA_PACKET_BITS) return -1;
  xe_bit_stream_init(&stream, (uint8_t *)packet, XE_XMA_PACKET_BITS);
  xe_bit_stream_set_offset(&stream, first);
  for (;; ++index) {
    if (stream.offset_bits == offset) return index;
    if (xe_bit_stream_remaining(&stream) < XE_XMA_LENGTH_BITS ||
        !xe_xma_frame_step(&stream))
      return -1;
  }
}

/* The frames that begin in the packet, and in @split whether the last runs
 * into the next. @cut_length counts one whose length the end cuts. */
static INLINE int32_t xe_xma_frame_count(const uint8_t *packet,
    int cut_length, int *split) {
  xe_bit_stream stream;
  uint32_t first = xe_xma_packet_first_frame(packet);
  uint32_t size;
  int32_t count = 0;
  *split = 0;
  if (first > (uint32_t)(XE_XMA_PACKET_BITS - XE_XMA_PACKET_HEADER_BITS -
                         (cut_length ? 1 : 0)))
    return 0;
  xe_bit_stream_init(&stream, (uint8_t *)packet, XE_XMA_PACKET_BITS);
  xe_bit_stream_set_offset(&stream, first);
  for (;;) {
    if (xe_bit_stream_remaining(&stream) < XE_XMA_LENGTH_BITS) {
      if (cut_length) {
        ++count;
        *split = 1;
      }
      return count;
    }
    ++count;
    size = (uint32_t)xe_bit_stream_peek(&stream, XE_XMA_LENGTH_BITS);
    if (size < XE_XMA_LENGTH_BITS || size == XE_XMA_LENGTH_NONE ||
        size > xe_bit_stream_remaining(&stream)) {
      *split = 1;
      return count;
    }
    if (!xe_xma_frame_step(&stream)) return count;
  }
}

/* The offset of the frame after the one at @offset of the packet, or 0 when
 * none follows in it. */
static INLINE uint32_t xe_xma_frame_after(const uint8_t *packet,
    uint32_t offset) {
  xe_bit_stream stream;
  uint32_t size;
  if (offset > XE_XMA_PACKET_BITS - XE_XMA_LENGTH_BITS) return 0;
  xe_bit_stream_init(&stream, (uint8_t *)packet, XE_XMA_PACKET_BITS);
  xe_bit_stream_set_offset(&stream, offset);
  size = (uint32_t)xe_bit_stream_peek(&stream, XE_XMA_LENGTH_BITS);
  if (!xe_xma_frame_step(&stream) || offset + size >= XE_XMA_PACKET_BITS)
    return 0;
  return offset + size;
}

#endif
