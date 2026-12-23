/* The C89 modules under xe::Arena, xe::RingBuffer, xe::BitStream and
 * xe::filesystem::WildcardEngine: libretro/core_arena.c, core_ring_buffer.h,
 * core_bit_stream.h and core_wildcard.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_arena.h"
#include "libretro/core_bit_stream.h"
#include "libretro/core_ring_buffer.h"
#include "libretro/core_wildcard.h"

static unsigned long seed = 99;
static unsigned next(unsigned n) {
  seed = seed * 1103515245ul + 12345ul;
  return (unsigned)((seed >> 16) & 0x7fff) % n;
}

static int fail(const char *what, unsigned long a, unsigned long b) {
  printf("FAIL: %s (%lu, %lu)\n", what, a, b);
  return 1;
}

/* A ring against a plain queue of the same bytes. */
static int test_ring(void) {
  static uint8_t memory[64 + 2], model[1 << 16], out[64], in[64];
  xe_ring_buffer ring;
  size_t head = 0, tail = 0;
  unsigned step, i;
  memory[0] = memory[65] = 0xEE;
  xe_ring_init(&ring, memory + 1, 64);
  if (xe_ring_read_count(&ring) != 0 || xe_ring_write_count(&ring) != 64)
    return fail("empty ring", 0, 0);
  for (step = 0; step < 20000; ++step) {
    unsigned queued = (unsigned)(tail - head);
    if (xe_ring_read_count(&ring) != queued % 64 && queued != 64)
      return fail("read count", step, queued);
    if (next(2) && queued < 63) {
      /* Never filled to the brim: equal offsets are an empty ring. */
      unsigned count = 1 + next(63 - queued);
      for (i = 0; i < count; ++i) in[i] = model[tail + i] = (uint8_t)next(256);
      if (next(4) == 0) {
        /* In place, as a producer with its own bytes does. */
        for (i = 0; i < count; ++i)
          ring.buffer[(ring.write_offset + i) % 64] = in[i];
        xe_ring_advance_write(&ring, count);
      } else if (xe_ring_write(&ring, in, count) != count) {
        return fail("write", step, count);
      }
      tail += count;
    } else if (queued) {
      unsigned count = 1 + next(queued);
      unsigned mode = next(3);
      if (mode == 0) {
        if (xe_ring_read(&ring, out, count) != count) return fail("read", step, count);
      } else {
        xe_ring_range range = xe_ring_begin_read(&ring, count);
        if (range.first_length + range.second_length != count ||
            (range.second_length && !range.second))
          return fail("lent range", step, count);
        memcpy(out, range.first, range.first_length);
        if (range.second) memcpy(out + range.first_length, range.second, range.second_length);
        if (mode == 1) xe_ring_end_read(&ring, range);
        else xe_ring_advance_read(&ring, count);
      }
      if (memcmp(out, model + head, count)) return fail("bytes read", step, count);
      head += count;
    }
    if (ring.read_offset >= 64 || ring.write_offset >= 64)
      return fail("offset at capacity", ring.read_offset, ring.write_offset);
    if (tail > sizeof(model) - 64) { head = tail = 0; xe_ring_init(&ring, memory + 1, 64); }
  }
  if (memory[0] != 0xEE || memory[65] != 0xEE) return fail("ring bounds", 0, 0);
  /* Big-endian words up to and across the end of the ring. */
  xe_ring_init(&ring, memory + 1, 16);
  for (i = 0; i < 16; ++i) ring.buffer[i] = (uint8_t)(i + 1);
  for (i = 0; i < 6; ++i) {
    uint32_t b = (i % 4) * 4 + 1;
    uint32_t want = (b << 24) | ((b + 1) << 16) | ((b + 2) << 8) | (b + 3);
    if (xe_ring_read_be32(&ring) != want) return fail("big-endian word", i, want);
    if (ring.read_offset != ((i + 1) % 4) * 4) return fail("word offset", i, ring.read_offset);
  }
  /* More than the capacity is the capacity. */
  xe_ring_init(&ring, memory + 1, 8);
  if (xe_ring_write(&ring, in, 100) != 8 || ring.write_offset != 0)
    return fail("oversized write", ring.write_offset, 0);
  return 0;
}

/* Fields against the same bits taken one at a time. */
static unsigned bit_at(const uint8_t *data, size_t bit) {
  return (data[bit >> 3] >> (7 - (bit & 7))) & 1;
}

static int test_bits(void) {
  static uint8_t data[64], out[72], want[72];
  xe_bit_stream stream;
  unsigned round, i;
  for (i = 0; i < sizeof(data); ++i) data[i] = (uint8_t)next(256);
  for (round = 0; round < 4000; ++round) {
    size_t size = 64 + next(sizeof(data) * 8 - 64 + 1);
    size_t offset = 0;
    xe_bit_stream_init(&stream, data, size);
    while (offset < size) {
      unsigned bits = next(58);
      uint64_t value, expect = 0;
      if (bits > size - offset) bits = (unsigned)(size - offset);
      for (i = 0; i < bits; ++i) expect = (expect << 1) | bit_at(data, offset + i);
      if (xe_bit_stream_remaining(&stream) != size - offset)
        return fail("bits remaining", round, (unsigned long)offset);
      value = next(2) ? xe_bit_stream_peek(&stream, bits) : expect;
      if (value != expect) return fail("peek", round, bits);
      if (xe_bit_stream_read(&stream, bits) != expect) return fail("read", round, bits);
      offset += bits;
      if (stream.offset_bits != offset) return fail("offset", round, bits);
      if (!bits && offset < size) { xe_bit_stream_advance(&stream, 1); ++offset; }
    }
    xe_bit_stream_advance(&stream, 100);
    if (stream.offset_bits != size) return fail("advance past the end", round, 0);
  }
  xe_bit_stream_init(&stream, data, sizeof(data) * 8);
  xe_bit_stream_set_offset(&stream, 3);
  if (xe_bit_stream_offset_valid(&stream, 4) || !xe_bit_stream_offset_valid(&stream, 11))
    return fail("field within a byte", 0, 0);
  xe_bit_stream_set_offset(&stream, 8);
  if (!xe_bit_stream_offset_valid(&stream, 1)) return fail("field at a byte", 0, 0);
  /* Copies: every bit of the span lands where it was in its bytes, and the
   * bits around it in the first and last byte are left. */
  for (round = 0; round < 4000; ++round) {
    size_t start = next(200), bits = 8 + next(250), in_byte = start & 7;
    size_t bytes = (in_byte + bits + 7) >> 3;
    xe_bit_stream_init(&stream, data, sizeof(data) * 8);
    xe_bit_stream_set_offset(&stream, start);
    memset(out, 0, sizeof(out));
    memset(want, 0, sizeof(want));
    for (i = 0; i < bits; ++i)
      if (bit_at(data, start + i))
        want[(in_byte + i) >> 3] |= (uint8_t)(0x80 >> ((in_byte + i) & 7));
    if (xe_bit_stream_copy(&stream, out, bits) != in_byte) return fail("copy position", round, 0);
    if (stream.offset_bits != start + bits) return fail("copy offset", round, 0);
    if (memcmp(out, want, bytes) || out[bytes]) return fail("copied bits", round, (unsigned long)bits);
  }
  return 0;
}

static int test_arena(void) {
  xe_arena arena;
  uint8_t *first, *p, *q;
  uint8_t copy[64];
  unsigned round, i;
  xe_arena_init(&arena, 16384);
  if (xe_arena_size(&arena) != 0) return fail("new arena", 0, 0);
  first = (uint8_t *)xe_arena_alloc(&arena, 3, 1);
  if (!first || ((size_t)first & 15)) return fail("chunk alignment", 0, 0);
  memcpy(first, "abc", 3);
  p = (uint8_t *)xe_arena_alloc(&arena, 8, 8);
  if (p != first + 8) return fail("aligned allocation", (unsigned long)(p - first), 8);
  memcpy(p, "12345678", 8);
  q = (uint8_t *)xe_arena_alloc(&arena, 5, 1);
  if (q != p + 8) return fail("next allocation", 0, 0);
  xe_arena_rewind(&arena, 5);
  if (xe_arena_alloc(&arena, 2, 1) != q) return fail("rewind", 0, 0);
  memcpy(q, "zz", 2);
  if (xe_arena_size(&arena) != 18 || xe_arena_copy(&arena, copy, sizeof(copy)) != 18 ||
      memcmp(copy, "abc", 3) || memcmp(copy + 8, "12345678zz", 10))
    return fail("contents", (unsigned long)xe_arena_size(&arena), 18);
  if (xe_arena_copy(&arena, copy, 5) != 5) return fail("bounded copy", 0, 0);
  /* Past the first chunk, through a reset, and again: the same memory, with
   * nothing allocated the second time round. */
  for (round = 0; round < 3; ++round) {
    xe_arena_chunk *second;
    size_t total = 0;
    xe_arena_reset(&arena);
    if (xe_arena_size(&arena) != 0) return fail("reset", round, 0);
    for (i = 0; i < 40; ++i) {
      p = (uint8_t *)xe_arena_alloc(&arena, 1000, 16);
      if (!p || ((size_t)p & 15)) return fail("allocation", round, i);
      memset(p, (int)i, 1000);
      total += 1000;
      if (i == 0 && p != first) return fail("chunk reused", round, 0);
    }
    second = arena.head->next;
    if (!second || arena.head->capacity - arena.head->offset < XE_ARENA_SLACK)
      return fail("slack kept", round, 0);
    /* Padding to 16 counts: 1000 is not a multiple of it. */
    if (xe_arena_size(&arena) < total) return fail("size", round, 0);
  }
  /* Larger than a chunk: a chunk of its own, not a write past one. */
  p = (uint8_t *)xe_arena_alloc(&arena, 100000, 16);
  if (!p) return fail("oversized allocation", 0, 0);
  memset(p, 0x5a, 100000);
  if (arena.active->capacity < 100000 + XE_ARENA_SLACK) return fail("oversized chunk", 0, 0);
  /* After a reset small chunks are passed over for it, not overrun. */
  xe_arena_reset(&arena);
  q = (uint8_t *)xe_arena_alloc(&arena, 100000, 16);
  if (q != p) return fail("oversized chunk reused", 0, 0);
  if (xe_arena_size(&arena) != 100000) return fail("size past skipped chunks", (unsigned long)xe_arena_size(&arena), 100000);
  xe_arena_debug_fill(&arena);
  if (first[0] != 0xCD || p[99999] != 0xCD) return fail("debug fill", 0, 0);
  xe_arena_close(&arena);
  if (arena.head || arena.active) return fail("close", 0, 0);
  xe_arena_close(&arena);
  return 0;
}

static int wild(const char *pattern, const char *name, int want) {
  xe_wildcard wildcard;
  int got;
  if (!xe_wildcard_set(&wildcard, pattern, strlen(pattern))) return 1;
  got = xe_wildcard_match(&wildcard, name, strlen(name));
  if (got != want) {
    printf("FAIL: pattern \"%s\" on \"%s\" is %d\n", pattern, name, got);
    return 1;
  }
  return 0;
}

static int test_wildcard(void) {
  static char long_pattern[XE_WILDCARD_PATTERN_MAX + 2];
  xe_wildcard wildcard;
  int bad = 0;
  bad += wild("", "anything", 1);
  bad += wild("*", "anything", 1);
  bad += wild("*", "", 1);
  bad += wild("default.xex", "DEFAULT.XEX", 1);
  bad += wild("default.xex", "default.xe", 0);
  bad += wild("default.xex", "xdefault.xex", 0);
  bad += wild("default.xex", "default.xexx", 0);
  bad += wild("*.XEX", "default.xex", 1);
  bad += wild("*.xex", "default.xbe", 0);
  bad += wild("save*", "SaveGame01", 1);
  bad += wild("save*", "asave", 0);
  bad += wild("s*e*1", "savegame01", 1);
  bad += wild("s*e*1", "savegame02", 0);
  bad += wild("????????", "4D530004", 1);
  bad += wild("????????", "4D53000", 0);
  bad += wild("a?c", "abc", 1);
  bad += wild("a?c", "ac", 0);
  bad += wild("?bc", "abc", 1);
  bad += wild("a*", "A", 1);
  bad += wild("*a*", "bbAbb", 1);
  bad += wild("*a*", "bbbb", 0);
  bad += wild("\xc3\x89*", "\xc3\x89t\xc3\xa9", 1);
  bad += wild("\xc3\xa9*", "\xc3\x89t\xc3\xa9", 0);
  /* As it has always matched, not as a glob would: a pattern ending in a
   * wildcard takes a longer name, and text after a "*" is only looked for
   * where it first occurs. */
  bad += wild("ab?", "abcd", 1);
  bad += wild("????????", "4D5300040", 1);
  bad += wild("*.dat", "a.dat.dat", 0);
  bad += wild("*a", "aa", 0);
  if (bad) return 1;
  memset(long_pattern, 'a', sizeof(long_pattern) - 1);
  if (xe_wildcard_set(&wildcard, long_pattern, XE_WILDCARD_PATTERN_MAX + 1) ||
      xe_wildcard_match(&wildcard, long_pattern, XE_WILDCARD_PATTERN_MAX + 1))
    return fail("pattern too long to keep", 0, 0);
  if (!xe_wildcard_set(&wildcard, long_pattern, XE_WILDCARD_PATTERN_MAX) ||
      !xe_wildcard_match(&wildcard, long_pattern, XE_WILDCARD_PATTERN_MAX))
    return fail("longest pattern", 0, 0);
  return 0;
}

int main(void) {
  if (test_ring() || test_bits() || test_arena() || test_wildcard()) return 1;
  puts("PASS: ring offsets, lent ranges and words; bit fields and copies; arena chunks, reuse and oversized allocations; wildcard patterns");
  return 0;
}
