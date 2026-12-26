/* Exports on their way to guest memory: every byte is to end up with what was
 * written to it last, by an export or by something that dropped it. */
#include "libretro/core_memexport_staged.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define BYTES 4096

static xe_staged s;
static uint32_t guest[BYTES], wanted[BYTES], buffers[XE_STAGED_BUFFERS][BYTES];
static uint32_t seed = 1;
static uint32_t rnd(uint32_t below) {
  seed = seed * 1103515245u + 12345u;
  return (seed >> 8) % below;
}

static void copy_out(void) {
  uint32_t i, j;
  for (i = 0; i < s.count; ++i) {
    const xe_staged_copy *copy = &s.copies[i];
    CHECK(copy->length && s.buffers[copy->buffer].size >= copy->offset + copy->length);
    for (j = 0; j < copy->length; ++j) guest[copy->address + j] = buffers[copy->buffer][copy->offset + j];
  }
  s.count = 0;
  CHECK(!memcmp(guest, wanted, sizeof(guest)));
}

int main(void) {
  uint32_t step, i, index, stamp = 0, most = 0, went = 0, aged = 0;
  uint64_t frame = 1, bytes;
  for (step = 0; step < 200000; ++step) {
    const uint32_t what = rnd(100);
    /* Few places, so that keys come again and ranges overlap. */
    uint32_t address = rnd(40) * 97, length = 1 + rnd(12) * 31;
    if (length > BYTES - address) length = BYTES - address;
    ++stamp;
    if (what < 50) {
      const uint64_t key = ((uint64_t)address << 32) | length;
      const uint32_t size = length < 100 ? 4u << 20 : 1u << 20;
      index = xe_staged_find(&s, key, frame);
      if (index == XE_STAGED_NONE) {
        while ((i = xe_staged_surplus(&s, size, frame)) != XE_STAGED_NONE) {
          CHECK(s.buffers[i].frame < frame && s.bytes + size > XE_STAGED_BYTES);
          xe_staged_gone(&s, i);
          ++went;
        }
        index = xe_staged_room(&s);
        CHECK(index != XE_STAGED_NONE && !s.buffers[index].size);
        xe_staged_made(&s, index, key, size, frame);
      }
      CHECK(xe_staged_find(&s, key, frame) == index);
      for (i = 0; i < length; ++i) { buffers[index][i] = stamp; wanted[address + i] = stamp; }
      if (!xe_staged_put(&s, index, address, length)) CHECK(0);
    } else if (what < 90) {
      xe_staged_drop(&s, address, length);
      for (i = 0; i < length; ++i) guest[address + i] = wanted[address + i] = stamp;
    } else {
      /* The end of a frame, after which any buffer may go. */
      copy_out();
      ++frame;
      while (frame > 20 && (i = xe_staged_old(&s, frame - 20)) != XE_STAGED_NONE) { xe_staged_gone(&s, i); ++aged; }
    }
    if (s.count > most) most = s.count;
    for (bytes = 0, i = 0; i < XE_STAGED_BUFFERS; ++i) { bytes += s.buffers[i].size; CHECK(!s.buffers[i].size || i < s.used); }
    CHECK(bytes == s.bytes && (!s.used || s.buffers[s.used - 1].size));
  }
  CHECK(went && aged && most > 10);
  xe_staged_drop(&s, 0, 0);
  /* All in use in one frame, over the bytes: none goes, until there is no
   * room. Then the oldest one does, whatever the bytes. */
  memset(&s, 0, sizeof(s));
  for (i = 0; i < XE_STAGED_BUFFERS; ++i) {
    CHECK(xe_staged_surplus(&s, 1u << 20, 7) == XE_STAGED_NONE && xe_staged_room(&s) == i);
    xe_staged_made(&s, i, i + 1, 1u << 20, 7);
    CHECK(xe_staged_put(&s, i, i * 16, 9));
  }
  CHECK(xe_staged_room(&s) == XE_STAGED_NONE && xe_staged_surplus(&s, 1, 7) == XE_STAGED_NONE);
  CHECK(xe_staged_find(&s, 1, 8) == 0 && xe_staged_surplus(&s, 1, 8) == 1);
  /* Splits until there is no room: a part may be lost, but none is wrong. */
  for (i = 0; i < XE_STAGED_BUFFERS; ++i) xe_staged_drop(&s, i * 16 + 4, 1);
  CHECK(s.count == XE_STAGED_COPIES);
  xe_staged_drop(&s, 1, 1);
  CHECK(s.count == XE_STAGED_COPIES && s.copies[0].address == 0 && s.copies[0].length == 1);
  xe_staged_forget(&s, 0);
  CHECK(s.count == XE_STAGED_COPIES - 2 && s.copies[0].buffer == 1);
  CHECK(xe_staged_put(&s, 0, 0, 9) && s.count == XE_STAGED_COPIES - 1);
  s.count = XE_STAGED_COPIES;
  s.copies[XE_STAGED_COPIES - 1].buffer = 9;
  CHECK(xe_staged_put(&s, 9, 0, 9));
  xe_staged_gone(&s, 9);
  for (i = 0; i < s.count; ++i) CHECK(s.copies[i].buffer != 9);
  CHECK(xe_staged_room(&s) == 9);
  puts("staged exports: PASS");
  return 0;
}
