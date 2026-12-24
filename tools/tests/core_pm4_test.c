/* The bounds of the guest's GPU packets: words, registers and memory. */
#include "libretro/core_pm4.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

int main(void) {
  uint32_t opcode, at;
  /* No packet without a word, and none that asks for more than six. */
  for (opcode = 0; opcode < 0x80; ++opcode) {
    uint32_t words = xe_pm4_min_words(opcode);
    CHECK(words >= 1 && words <= 6);
  }
  CHECK(xe_pm4_min_words(0x10) == 1); /* NOP */
  CHECK(xe_pm4_min_words(0x2D) == 1); /* SET_CONSTANT: the offset */
  CHECK(xe_pm4_min_words(0x36) == 1); /* DRAW_INDX_2 */
  CHECK(xe_pm4_min_words(0x3F) == 2); /* INDIRECT_BUFFER */
  CHECK(xe_pm4_min_words(0x3C) == 5); /* WAIT_REG_MEM */
  CHECK(xe_pm4_min_words(0x45) == 6); /* COND_WRITE */
  CHECK(xe_pm4_min_words(0x64) == 4); /* XE_SWAP */

  CHECK(xe_pm4_registers(0, 16, 0x5003) == 16);
  CHECK(xe_pm4_registers(0x4FFF, 4, 0x5003) == 4);
  CHECK(xe_pm4_registers(0x4FFF, 5, 0x5003) == 4);
  CHECK(xe_pm4_registers(0x5003, 1, 0x5003) == 0);
  CHECK(xe_pm4_registers(0xFFFFFFFFu, 0xFFFFFFFFu, 0x5003) == 0);
  CHECK(xe_pm4_registers(1, 0xFFFFFFFFu, 0x5003) == 0x5002);

  CHECK(xe_pm4_memory_words(0, 0xFFFFF) == 0xFFFFF);
  CHECK(xe_pm4_memory_words(0x1FFFFFFCu, 1) == 1);
  CHECK(xe_pm4_memory_words(0x1FFFFFFCu, 2) == 1);
  /* The same memory by its other names. */
  CHECK(xe_pm4_memory_words(0xBFFFFFF0u, 100) == 4);
  CHECK(xe_pm4_memory_words(0xFFFFFFFFu, 100) == 0);
  CHECK(xe_pm4_memory_words(0x20000000u, 5) == 5);
  for (at = 0; at < 64; at += 4)
    CHECK(xe_pm4_memory_words(0x20000000u - 64 + at, 16) == (64 - at) / 4);
  puts("GPU packet bounds: PASS");
  return 0;
}
