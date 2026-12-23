#ifndef XENIA_LIBRETRO_CORE_RING_BUFFER_H_
#define XENIA_LIBRETRO_CORE_RING_BUFFER_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_endianness.h>
#include <retro_inline.h>

/* A read and a write offset over memory someone else owns: the guest's
 * command ring and the audio decoders' output rings. Nothing is allocated
 * and nothing is locked; one side reads and one writes. An offset that
 * reaches the capacity is zero, so equal offsets are an empty ring. */

typedef struct xe_ring_buffer {
  uint8_t *buffer;
  uint32_t capacity;
  uint32_t read_offset;
  uint32_t write_offset;
} xe_ring_buffer;

/* Up to two spans of the ring lent for reading in place; @second is NULL
 * when the bytes did not wrap. */
typedef struct xe_ring_range {
  const uint8_t *first;
  const uint8_t *second;
  uint32_t first_length;
  uint32_t second_length;
} xe_ring_range;

static INLINE void xe_ring_init(xe_ring_buffer *ring, uint8_t *buffer,
    size_t capacity) {
  ring->buffer = buffer;
  ring->capacity = (uint32_t)capacity;
  ring->read_offset = 0;
  ring->write_offset = 0;
}

/* Bytes written and not yet read. */
static INLINE uint32_t xe_ring_read_count(const xe_ring_buffer *ring) {
  uint32_t read = ring->read_offset, write = ring->write_offset;
  return read <= write ? write - read : (ring->capacity - read) + write;
}

/* Bytes that can be written: all of it when the ring is empty. */
static INLINE uint32_t xe_ring_write_count(const xe_ring_buffer *ring) {
  uint32_t read = ring->read_offset, write = ring->write_offset;
  if (read == write) return ring->capacity;
  return write < read ? read - write : (ring->capacity - write) + read;
}

static INLINE uint32_t xe_ring_step(uint32_t offset, uint32_t count,
    uint32_t capacity) {
  return offset + count < capacity ? offset + count
                                   : count - (capacity - offset);
}

static INLINE void xe_ring_advance_read(xe_ring_buffer *ring, size_t count) {
  ring->read_offset =
      xe_ring_step(ring->read_offset, (uint32_t)count, ring->capacity);
}

static INLINE void xe_ring_advance_write(xe_ring_buffer *ring, size_t count) {
  ring->write_offset =
      xe_ring_step(ring->write_offset, (uint32_t)count, ring->capacity);
}

/* Lends the next @count bytes, at most the capacity, where they are. The
 * read offset moves with xe_ring_end_read. */
static INLINE xe_ring_range xe_ring_begin_read(const xe_ring_buffer *ring,
    size_t count_in) {
  xe_ring_range range;
  uint32_t count = (uint32_t)count_in;
  if (count > ring->capacity) count = ring->capacity;
  range.first = NULL;
  range.second = NULL;
  range.first_length = 0;
  range.second_length = 0;
  if (!count) return range;
  range.first = ring->buffer + ring->read_offset;
  if (ring->read_offset + count < ring->capacity) {
    range.first_length = count;
  } else {
    range.first_length = ring->capacity - ring->read_offset;
    range.second_length = count - range.first_length;
    range.second = ring->buffer;
  }
  return range;
}

static INLINE void xe_ring_end_read(xe_ring_buffer *ring,
    xe_ring_range range) {
  if (range.second) ring->read_offset = range.second_length;
  else ring->read_offset += range.first_length;
}

/* Copies out @count bytes, at most the capacity, and returns how many. */
static INLINE size_t xe_ring_read(xe_ring_buffer *ring, void *out,
    size_t count_in) {
  uint32_t count = (uint32_t)count_in;
  if (count > ring->capacity) count = ring->capacity;
  if (!count) return 0;
  if (ring->read_offset + count < ring->capacity) {
    memcpy(out, ring->buffer + ring->read_offset, count);
    ring->read_offset += count;
  } else {
    uint32_t left = ring->capacity - ring->read_offset;
    uint32_t right = count - left;
    memcpy(out, ring->buffer + ring->read_offset, left);
    memcpy((uint8_t *)out + left, ring->buffer, right);
    ring->read_offset = right;
  }
  return count;
}

/* Copies in @count bytes, at most the capacity, and returns how many. */
static INLINE size_t xe_ring_write(xe_ring_buffer *ring, const void *in,
    size_t count_in) {
  uint32_t count = (uint32_t)count_in;
  if (count > ring->capacity) count = ring->capacity;
  if (!count) return 0;
  if (ring->write_offset + count < ring->capacity) {
    memcpy(ring->buffer + ring->write_offset, in, count);
    ring->write_offset += count;
  } else {
    uint32_t left = ring->capacity - ring->write_offset;
    uint32_t right = count - left;
    memcpy(ring->buffer + ring->write_offset, in, left);
    memcpy(ring->buffer, (const uint8_t *)in + left, right);
    ring->write_offset = right;
  }
  return count;
}

/* The next big-endian word of a ring of whole words read at a word
 * boundary, as the guest's command ring is: it cannot straddle the end. */
static INLINE uint32_t xe_ring_read_be32(xe_ring_buffer *ring) {
  uint32_t offset = ring->read_offset, next = offset + 4, value;
  if (next == ring->capacity) next = 0;
  ring->read_offset = next;
  memcpy(&value, ring->buffer + offset, sizeof(value));
  return retro_be_to_cpu32(value);
}

#endif
