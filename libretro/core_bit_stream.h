#ifndef XENIA_LIBRETRO_CORE_BIT_STREAM_H_
#define XENIA_LIBRETRO_CORE_BIT_STREAM_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_endianness.h>
#include <retro_inline.h>

/* Big-endian bit fields read where they lie in memory someone else owns,
 * as XMA packets are. Nothing is allocated. Reads take eight bytes at a
 * time and never past the stream's last byte; a stream given as shorter
 * than eight bytes still has to have that much memory behind it. */

typedef struct xe_bit_stream {
  uint8_t *buffer;
  size_t offset_bits;
  size_t size_bits;
} xe_bit_stream;

static INLINE void xe_bit_stream_init(xe_bit_stream *stream, uint8_t *buffer,
    size_t size_bits) {
  stream->buffer = buffer;
  stream->offset_bits = 0;
  stream->size_bits = size_bits;
}

/* An offset past the end is the end. */
static INLINE void xe_bit_stream_set_offset(xe_bit_stream *stream,
    size_t offset_bits) {
  stream->offset_bits =
      offset_bits < stream->size_bits ? offset_bits : stream->size_bits;
}

static INLINE void xe_bit_stream_advance(xe_bit_stream *stream,
    size_t bits) {
  xe_bit_stream_set_offset(stream, stream->offset_bits + bits);
}

static INLINE size_t xe_bit_stream_remaining(const xe_bit_stream *stream) {
  return stream->size_bits - stream->offset_bits;
}

/* False for a field that starts inside a byte and would end inside that
 * same byte. */
static INLINE int xe_bit_stream_offset_valid(const xe_bit_stream *stream,
    size_t bits) {
  size_t in_byte = stream->offset_bits & 7;
  return !(in_byte && (int32_t)(bits - 8 - in_byte) < 0);
}

/* The next @bits bits, 0 to 57 of them, without moving. Fifty-seven is
 * what eight bytes hold from any bit of the first. */
static INLINE uint64_t xe_bit_stream_peek(const xe_bit_stream *stream,
    size_t bits) {
  /* The eight bytes end with the stream's last one, where the stream is
   * that long. */
  size_t byte = stream->offset_bits >> 3;
  size_t last = (stream->size_bits + 7 - 64) >> 3;
  size_t in_bytes;
  uint64_t value;
  if (!bits) return 0;
  if (last < byte) byte = last;
  in_bytes = stream->offset_bits - (byte << 3);
  memcpy(&value, stream->buffer + byte, sizeof(value));
  value = retro_be_to_cpu64(value);
  value >>= 64 - (in_bytes + bits);
  return value & ((((uint64_t)1) << bits) - 1);
}

static INLINE uint64_t xe_bit_stream_read(xe_bit_stream *stream,
    size_t bits) {
  uint64_t value = xe_bit_stream_peek(stream, bits);
  xe_bit_stream_advance(stream, bits);
  return value;
}

/* Copies @bits bits to @out at the bit position they have in their own
 * first byte, leaving the other bits of @out's first and last byte, and
 * moves past them. Returns that position, 0 to 7. */
static INLINE size_t xe_bit_stream_copy(xe_bit_stream *stream, uint8_t *out,
    size_t bits) {
  size_t byte = stream->offset_bits >> 3;
  size_t in_byte = stream->offset_bits & 7;
  size_t left = bits, written = 0;
  if (in_byte) {
    size_t head = 8 - in_byte;
    uint8_t keep = (uint8_t)~(((uint8_t)1 << in_byte) - 1);
    uint64_t value = xe_bit_stream_peek(stream, head);
    out[written] = (uint8_t)((out[written] & keep) | (uint8_t)value);
    left -= head;
    xe_bit_stream_advance(stream, head);
    ++written;
  }
  if (left >= 8) {
    size_t whole = left >> 3;
    memcpy(out + written, stream->buffer + byte + written, whole);
    written += whole;
    xe_bit_stream_advance(stream, whole << 3);
    left -= whole << 3;
  }
  if (left) {
    uint8_t keep = (uint8_t)(((uint8_t)1 << left) - 1);
    uint64_t value = xe_bit_stream_peek(stream, left) << (8 - left);
    out[written] = (uint8_t)((out[written] & keep) | (uint8_t)value);
    xe_bit_stream_advance(stream, left);
  }
  return in_byte;
}

#endif
