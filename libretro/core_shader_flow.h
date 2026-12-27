/* What each control flow instruction of a shader writes, and what may have
 * been written before it: registers for labels that are jumped back to
 * (core_shader_reentry.h), and exported memory elements, eM0 to eM4. One
 * thread fills it. Without memory it says everything may have been written,
 * which is always safe. */
#ifndef XE_CORE_SHADER_FLOW_H
#define XE_CORE_SHADER_FLOW_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#include "libretro/core_shader_reentry.h"

#define XE_SHADER_EXPORTS_ALL 0x1Fu

/* Zeroes are one of a shader without either. */
typedef struct xe_shader_flow {
  uint32_t count;            /* of control flow instructions */
  bool registers_unknown;
  bool exports_unknown;
  uint64_t *registers;       /* written by each, and then @count reentered */
  uint8_t *exports;          /* written by each, and then @count before it */
} xe_shader_flow;

/* Without it, xe_shader_flow_write_registers does nothing. */
static INLINE void xe_shader_flow_track_registers(xe_shader_flow *flow,
    uint32_t count) {
  flow->count = count;
  if (!count || flow->registers) return;
  flow->registers = (uint64_t *)calloc((size_t)count * 2, sizeof(uint64_t));
  flow->registers_unknown = !flow->registers;
}

static INLINE void xe_shader_flow_write_registers(xe_shader_flow *flow,
    uint32_t index, uint64_t components) {
  if (flow->registers && index < flow->count)
    flow->registers[index] |= components;
}

/* @count is the same for all. */
static INLINE void xe_shader_flow_write_export(xe_shader_flow *flow,
    uint32_t count, uint32_t index, uint32_t element) {
  if (!flow->exports && !flow->exports_unknown) {
    flow->count = count;
    flow->exports = (uint8_t *)calloc(count ? count : 1, 2);
    flow->exports_unknown = !flow->exports;
  }
  if (flow->exports && index < flow->count)
    flow->exports[index] |= (uint8_t)(1u << element);
}

/* Components of registers 0 to 15, 4 bits each, that may have been written
 * when it is jumped back to. */
static INLINE uint64_t xe_shader_flow_reentered(const xe_shader_flow *flow,
    uint32_t index) {
  if (flow->registers_unknown) return ~(uint64_t)0;
  return flow->registers && index < flow->count
      ? flow->registers[flow->count + index] : 0;
}

/* By the instructions it executes. */
static INLINE uint8_t xe_shader_flow_exports_by(const xe_shader_flow *flow,
    uint32_t index) {
  if (flow->exports_unknown) return XE_SHADER_EXPORTS_ALL;
  return flow->exports && index < flow->count ? flow->exports[index] : 0;
}

/* Since the last alloc, on any way to it. */
static INLINE uint8_t xe_shader_flow_exports_before(
    const xe_shader_flow *flow, uint32_t index) {
  if (flow->exports_unknown) return XE_SHADER_EXPORTS_ALL;
  return flow->exports && index < flow->count
      ? flow->exports[flow->count + index] : 0;
}

/* Follows what each instruction writes to those after it, in the packed
 * host-endian microcode. An instruction is gone through again only when more
 * is known to come before it, five times at most. Returns what may have been
 * written before the end. */
static INLINE uint8_t xe_shader_flow_follow_exports(xe_shader_flow *flow,
    const uint32_t *words, size_t word_count) {
  uint32_t *waiting;
  uint8_t *before;
  uint32_t i, j, low, high, opcode, targets[2], target_count, waiting_count;
  uint8_t written = 0, at_end = 0, out;
  const uint32_t *pair;
  if (flow->exports_unknown) return XE_SHADER_EXPORTS_ALL;
  if (!flow->exports || (size_t)(flow->count / 2) * 3 > word_count) return 0;
  waiting = (uint32_t *)malloc((size_t)flow->count * sizeof(uint32_t));
  if (!waiting) {
    flow->exports_unknown = true;
    return XE_SHADER_EXPORTS_ALL;
  }
  before = flow->exports + flow->count;
  waiting_count = 0;
  for (i = flow->count; i--;) {
    written |= flow->exports[i];
    waiting[waiting_count++] = i;
    before[i] = 0x80; /* waiting */
  }
  while (waiting_count) {
    i = waiting[--waiting_count];
    before[i] &= 0x7F;
    pair = words + (size_t)(i >> 1) * 3;
    low = i & 1 ? (pair[1] >> 16) | (pair[2] << 16) : pair[0];
    high = i & 1 ? pair[2] >> 16 : pair[1] & 0xFFFFu;
    opcode = (high >> 12) & 0xF;
    /* A subroutine is taken to write all there is. */
    out = (uint8_t)(before[i] | flow->exports[i] | (opcode == 9 ? written : 0));
    if (!out) continue;
    target_count = 0;
    switch (opcode) {
      case 2: /* exece */
        at_end |= out;
        break;
      case 4: case 6: case 14: /* cexece and like it */
        at_end |= out;
        targets[target_count++] = i + 1;
        break;
      case 7: case 8: case 9: /* loop, endloop, ccall */
        targets[target_count++] = low & 0x1FFFu;
        targets[target_count++] = i + 1;
        break;
      case 11: /* cjmp */
        targets[target_count++] = low & 0x1FFFu;
        if (!(low & 0x2000u)) targets[target_count++] = i + 1;
        break;
      case 10: /* ret */
      case 12: /* alloc, which ends the export before it */
        break;
      default:
        targets[target_count++] = i + 1;
        break;
    }
    for (j = 0; j < target_count; ++j) {
      const uint32_t next = targets[j];
      if (next >= flow->count) {
        at_end |= out; /* off the end of the program */
        continue;
      }
      if ((before[next] & out) == out) continue;
      if (!(before[next] & 0x80)) {
        waiting[waiting_count++] = next;
        before[next] |= 0x80;
      }
      before[next] |= out;
    }
  }
  free(waiting);
  return at_end;
}

static INLINE void xe_shader_flow_free(xe_shader_flow *flow) {
  free(flow->registers);
  free(flow->exports);
  memset(flow, 0, sizeof(*flow));
}

#endif
