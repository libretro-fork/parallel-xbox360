/* libretro/core_readback_ring.h: over GPUs that finish at once, late, in
 * bursts and never, no slot is written while its copy is in flight, no
 * picture is shown twice or out of order, and a GPU that keeps up shows
 * every picture one call after it was copied. */
#include <stdio.h>

#include "libretro/core_readback_ring.h"

static unsigned long seed = 12345;
static unsigned next(unsigned n) {
  seed = seed * 1103515245ul + 12345ul;
  return (unsigned)((seed >> 16) & 0x7fff) % n;
}

static int run(int mode, int keep_shown, unsigned calls, unsigned *shown_out,
    unsigned *copied_out) {
  xe_readback_ring ring;
  uint64_t value = 0, completed = 0, last_shown = 0;
  unsigned call, shown = 0, copied = 0;
  xe_readback_ring_reset(&ring);
  if (!xe_readback_ring_idle(&ring, 0) || xe_readback_ring_newest(&ring, 0) != -1)
    return 1;
  for (call = 0; call < calls; ++call) {
    int slot, keep = -1;
    /* How far the GPU got since the last call. */
    if (mode == 0) completed = value;
    else if (mode == 1) completed = value ? value - 1 : 0;
    else if (mode == 2) { if (next(4) == 0) completed = value; }
    else if (mode == 3) { if (completed < value) completed += next(2); }
    else if (mode == 4) { if (call < 8) completed = value; }
    slot = xe_readback_ring_newest(&ring, completed);
    if (slot >= 0) {
      if (ring.submitted[slot] > completed || ring.submitted[slot] <= last_shown) return 2;
      xe_readback_ring_show(&ring, slot);
      last_shown = ring.submitted[slot];
      ++shown;
      if (keep_shown) keep = slot;
      if (xe_readback_ring_newest(&ring, completed) != -1) return 3;
    }
    /* A GPU that keeps up shows the copy of the call before. */
    if (mode == 0 && call && last_shown != value) return 4;
    slot = xe_readback_ring_writable(&ring, completed, keep);
    if (slot >= 0) {
      if (ring.submitted[slot] > completed || slot == keep) return 5;
      xe_readback_ring_submit(&ring, slot, ++value);
      ++copied;
      if (xe_readback_ring_idle(&ring, completed)) return 6;
    } else if (xe_readback_ring_idle(&ring, completed) && keep < 0) return 7;
    if (!xe_readback_ring_idle(&ring, value)) return 8;
  }
  *shown_out = shown;
  *copied_out = copied;
  return 0;
}

int main(void) {
  static const char *const names[] = { "at once", "a call late", "in bursts",
      "falling behind", "stalled" };
  unsigned mode, shown, copied;
  /* With the slot shown free again at once, then kept through the call. */
  for (mode = 0; mode < 10; ++mode) {
    int keep = mode >= 5;
    int error;
    if (keep) mode -= 5;
    error = run((int)mode, keep, 20000, &shown, &copied);
    if (error) {
      printf("FAIL: GPU %s, keep %d: check %d\n", names[mode], keep, error);
      return 1;
    }
    if ((mode == 0 && (copied != 20000 || shown != 19999)) ||
        (mode == 1 && (copied != 20000 || shown != 19998)) ||
        (mode == 4 && (copied != 8 + XE_READBACK_RING_SLOTS - 1 || shown != 7)) ||
        !shown || shown > copied) {
      printf("FAIL: GPU %s: %u copied, %u shown\n", names[mode], copied, shown);
      return 1;
    }
    if (keep) mode += 5;
  }
  puts("PASS: readback ring never writes a slot in flight or shows a picture twice; a GPU that keeps up shows every one");
  return 0;
}
