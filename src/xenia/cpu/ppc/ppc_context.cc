/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/ppc/ppc_context.h"

namespace xe {
namespace cpu {
namespace ppc {

uint64_t PPCContext::cr() const {
  uint64_t final_bits = 0;
  for (int i = 0; i < 8; ++i) {
    union {
      uint32_t value;
      struct {
        uint8_t lt;
        uint8_t gt;
        uint8_t eq;
        uint8_t so;
      };
    } crf;
    crf.value = *(&cr0.value + i);
    uint64_t bits = (crf.lt & 0x1) << 3 | (crf.gt & 0x1) << 2 |
                    (crf.eq & 0x1) << 1 | (crf.so & 0x1) << 0;
    final_bits |= bits << ((7 - i) * 4);
  }
  return final_bits;
}

void PPCContext::set_cr(uint64_t value) {
  for (int i = 0; i < 8; ++i) {
    union {
      uint32_t value;
      struct {
        uint8_t lt;
        uint8_t gt;
        uint8_t eq;
        uint8_t so;
      };
    } crf;
    const uint32_t bits = uint32_t(value >> ((7 - i) * 4));
    crf.lt = (bits >> 3) & 0x1;
    crf.gt = (bits >> 2) & 0x1;
    crf.eq = (bits >> 1) & 0x1;
    crf.so = bits & 0x1;
    *(&cr0.value + i) = crf.value;
  }
}

uint32_t PPCContext::xer() const {
  return (uint32_t(xer_so) & 0x1) << 31 | (uint32_t(xer_ov) & 0x1) << 30 |
         (uint32_t(xer_ca) & 0x1) << 29;
}

}  // namespace ppc
}  // namespace cpu
}  // namespace xe
