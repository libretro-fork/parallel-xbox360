/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_RING_BUFFER_H_
#define XENIA_BASE_RING_BUFFER_H_

#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

#include "xenia/base/assert.h"
#include "xenia/base/byte_order.h"
#include "xenia/base/math.h"
#include "xenia/base/memory.h"

#include "libretro/core_ring_buffer.h"

namespace xe {
/*
        todo: this class is CRITICAL to the performance of the entire emulator
        currently, about 0.74% cpu time is still taken up by ReadAndSwap, 0.23
   is used by read_count I believe that part of the issue is that smaller
   ringbuffers are kicking off an automatic prefetcher stream, that ends up
   reading ahead of the end of the ring because it can only go in a straight
   line it then gets a cache miss when it eventually wraps around to the start
   of the ring? really hard to tell whats going on there honestly, maybe we can
   occasionally prefetch the first line of the ring to L1? For the automatic
   prefetching i don't think there are any good options. I don't know if we have
   any control over where these buffers will be (they seem to be in guest memory
   :/), but if we did we could right-justify the buffer so that the final byte
   of the ring ends at the end of a page. i think most automatic prefetchers
   cannot cross page boundaries it does feel like something isnt right here
   though

        todo: microoptimization, we can change our size members to be uint32 so
   that the registers no longer need the rex prefix, shrinking the generated
   code a bit.. like i said, every bit helps in this class
*/
using ring_size_t = uint32_t;
// The offsets and their arithmetic are the C module's (core_ring_buffer.h);
// this adds the typed reads.
class RingBuffer {
 public:
  RingBuffer(uint8_t* buffer, size_t capacity) {
    xe_ring_init(&ring_, buffer, capacity);
  }

  uint8_t* buffer() const { return ring_.buffer; }
  ring_size_t capacity() const { return ring_.capacity; }
  bool empty() const { return ring_.read_offset == ring_.write_offset; }

  ring_size_t read_offset() const { return ring_.read_offset; }
  uintptr_t read_ptr() const {
    return uintptr_t(ring_.buffer) + static_cast<uintptr_t>(ring_.read_offset);
  }

  // todo: offset/ capacity_ is probably always 1 when its over, just check and
  // subtract instead
  void set_read_offset(size_t offset) {
    ring_.read_offset = static_cast<ring_size_t>(offset % ring_.capacity);
  }
  ring_size_t read_count() const { return xe_ring_read_count(&ring_); }

  ring_size_t write_offset() const { return ring_.write_offset; }
  uintptr_t write_ptr() const {
    return uintptr_t(ring_.buffer) + ring_.write_offset;
  }
  void set_write_offset(size_t offset) {
    ring_.write_offset = static_cast<ring_size_t>(offset) % ring_.capacity;
  }
  ring_size_t write_count() const { return xe_ring_write_count(&ring_); }

  // Reads on after |count| bytes from |start|, whatever was read of them.
  void set_read_after(ring_size_t start, size_t count) {
    ring_.read_offset =
        xe_ring_step(start, static_cast<ring_size_t>(count), ring_.capacity);
  }

  void AdvanceRead(size_t count) { xe_ring_advance_read(&ring_, count); }
  void AdvanceWrite(size_t count) { xe_ring_advance_write(&ring_, count); }

  using ReadRange = xe_ring_range;
  ReadRange BeginRead(size_t count) { return xe_ring_begin_read(&ring_, count); }
  void EndRead(ReadRange read_range) { xe_ring_end_read(&ring_, read_range); }

  /*
        BeginRead, but if there is a second Range it will prefetch all lines of
     it

                this does not prefetch the first range, because software
     prefetching can do that faster than we can
  */
  template <swcache::PrefetchTag tag>
  XE_FORCEINLINE ReadRange BeginPrefetchedRead(size_t count) {
    ReadRange range = BeginRead(count);

    if (range.second) {
      ring_size_t numlines =
          xe::align<ring_size_t>(range.second_length, XE_HOST_CACHE_LINE_SIZE) /
          XE_HOST_CACHE_LINE_SIZE;
      // chrispy: maybe unroll?
      for (ring_size_t i = 0; i < numlines; ++i) {
        swcache::Prefetch<tag>(range.second + (i * XE_HOST_CACHE_LINE_SIZE));
      }
    }
    return range;
  }

  size_t Read(uint8_t* buffer, size_t count) {
    return xe_ring_read(&ring_, buffer, count);
  }
  template <typename T>
  size_t Read(T* buffer, size_t count) {
    return xe_ring_read(&ring_, buffer, count);
  }

  template <typename T>
  T Read() {
    static_assert(std::is_fundamental<T>::value,
                  "Immediate read only supports basic types!");

    T imm;
    size_t read = xe_ring_read(&ring_, &imm, sizeof(T));
    assert_true(read == sizeof(T));
    return imm;
  }

  template <typename T>
  T ReadAndSwap() {
    static_assert(std::is_fundamental<T>::value,
                  "Immediate read only supports basic types!");

    T imm;
    size_t read = xe_ring_read(&ring_, &imm, sizeof(T));
    assert_true(read == sizeof(T));
    imm = xe::byte_swap(imm);
    return imm;
  }

  size_t Write(const uint8_t* buffer, size_t count) {
    return xe_ring_write(&ring_, buffer, count);
  }
  template <typename T>
  size_t Write(const T* buffer, size_t count) {
    return xe_ring_write(&ring_, buffer, count);
  }

  template <typename T>
  size_t Write(T& data) {
    return xe_ring_write(&ring_, &data, sizeof(T));
  }

 private:
  xe_ring_buffer ring_;
};

// The command ring's words, which are read at word boundaries.
template <>
inline uint32_t RingBuffer::ReadAndSwap<uint32_t>() {
  xenia_assert(ring_.capacity >= 4);
  return xe_ring_read_be32(&ring_);
}
}  // namespace xe

#endif  // XENIA_BASE_RING_BUFFER_H_
