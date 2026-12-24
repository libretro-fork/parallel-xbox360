#ifndef XENIA_LIBRETRO_CORE_PM4_H_
#define XENIA_LIBRETRO_CORE_PM4_H_

#include <stdint.h>

#include <retro_inline.h>

/* What the packets of the guest's command stream can say, against what there
 * is: the words of a packet, the registers and physical memory. Lengths,
 * addresses and register numbers are the title's. */

/* Buffers called from buffers. The hardware has two levels; one that calls
 * itself would have no last one. */
#define XE_PM4_MAX_DEPTH 8

/* The bytes of physical memory. */
#define XE_PM4_MEMORY 0x20000000u

/* The words a type 3 packet has at the least for its opcode, after the
 * header. A shorter one would take the rest from the packet after it. */
static INLINE uint32_t xe_pm4_min_words(uint32_t opcode) {
  switch (opcode) {
    case 0x22: /* DRAW_INDX: the visibility token and the initiator */
    case 0x27: /* IM_LOAD */
    case 0x2B: /* IM_LOAD_IMMEDIATE */
    case 0x37: /* INDIRECT_BUFFER_PFD */
    case 0x3E: /* REG_TO_MEM */
    case 0x3F: /* INDIRECT_BUFFER */
    case 0x50: /* SET_BIN_MASK */
    case 0x51: /* SET_BIN_SELECT */
    case 0x5A: /* EVENT_WRITE_EXT */
      return 2;
    case 0x21: /* REG_RMW */
    case 0x2F: /* LOAD_ALU_CONSTANT */
    case 0x58: /* EVENT_WRITE_SHD */
      return 3;
    case 0x64: /* XE_SWAP */
      return 4;
    case 0x3C: /* WAIT_REG_MEM */
      return 5;
    case 0x45: /* COND_WRITE */
      return 6;
    default:
      return 1;
  }
}

/* How many of @count registers from @base on are below @limit. */
static INLINE uint32_t xe_pm4_registers(uint32_t base, uint32_t count,
    uint32_t limit) {
  if (base >= limit) return 0;
  return count < limit - base ? count : limit - base;
}

/* How many of the @words words at the physical address of @address are in
 * physical memory. */
static INLINE uint32_t xe_pm4_memory_words(uint32_t address, uint32_t words) {
  uint32_t room = (XE_PM4_MEMORY - (address & (XE_PM4_MEMORY - 1))) / 4;
  return words < room ? words : room;
}

#endif
