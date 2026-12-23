/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <cstdint>
#include <cstring>

#include "xenia/cpu/compiler/passes/preempt_check_injection_pass.h"


#include "xenia/base/cvar.h"
#include "xenia/cpu/hir/hir_builder.h"

DECLARE_bool(guest_scheduler);

// Defined here rather than in a backend: the backends are mutually exclusive by
// target arch, and both emitters read this.
DEFINE_bool(
    log_safepoint_pc, false,
    "Record the guest address of every JIT safepoint a fiber passes, so the "
    "cooperative scheduler's no-progress report can name where a wedged "
    "fiber last checked in rather than only its link register. Costs a "
    "store on every loop back-edge; diagnostic only.",
    "CPU");

namespace xe {
namespace cpu {
namespace compiler {
namespace passes {

using namespace xe::cpu::hir;

PreemptCheckInjectionPass::PreemptCheckInjectionPass() : CompilerPass() {}

PreemptCheckInjectionPass::~PreemptCheckInjectionPass() {}

bool PreemptCheckInjectionPass::Run(HIRBuilder* builder) {
  // The bool return is pass success, not whether anything changed, and Compile
  // aborts the whole function on false.
  //
  // Read the cvar here, not in the ctor, so a per-title override applies.
  if (!cvars::guest_scheduler || !builder->first_block()) {
    return true;
  }
  // Blocks are laid out in guest address order, so every intra-function cycle
  // branches to an already-seen block. Calls, recursion and indirect branches
  // (bcctr lowers to CallIndirect) re-enter at the entry block.
  //
  // Each block's place in that order and whether it gets a check are kept in a
  // table in the pass's scratch arena, found by the block's address: nothing
  // is allocated for it, where two node-per-block sets were built and thrown
  // away for every function compiled.
  struct Mark {
    Block* block;
    bool seen;
    bool check;
  };
  size_t block_count = 0;
  for (auto block = builder->first_block(); block != nullptr;
       block = block->next) {
    ++block_count;
  }
  size_t table_size = 16;
  while (table_size < block_count * 2) {
    table_size *= 2;
  }
  Mark* marks = static_cast<Mark*>(
      scratch_arena()->Alloc(table_size * sizeof(Mark), alignof(Mark)));
  std::memset(marks, 0, table_size * sizeof(Mark));
  // The block's mark, made on first asking. The table is never more than half
  // full, so the walk always ends.
  const auto mark_of = [marks, table_size](Block* block) -> Mark& {
    size_t at = (reinterpret_cast<uintptr_t>(block) >> 4) * 0x9E3779B1u;
    for (;; ++at) {
      Mark& mark = marks[at & (table_size - 1)];
      if (!mark.block) {
        mark.block = block;
      }
      if (mark.block == block) {
        return mark;
      }
    }
  };
  mark_of(builder->first_block()).check = true;
  for (auto block = builder->first_block(); block != nullptr;
       block = block->next) {
    mark_of(block).seen = true;
    // Scan every instruction: a back-edge is not always in the trailing
    // branch run. A loop ending its block with a call hides the loop branch
    // from a tail-backward walk, leaving it to spin with no safepoint.
    for (auto instr = block->instr_head; instr != nullptr;
         instr = instr->next) {
      Label* label = nullptr;
      if (instr->opcode == &OPCODE_BRANCH_info) {
        label = instr->src1.label;
      } else if (instr->opcode == &OPCODE_BRANCH_TRUE_info ||
                 instr->opcode == &OPCODE_BRANCH_FALSE_info) {
        label = instr->src2.label;
      }
      if (label && label->block) {
        Mark& target = mark_of(label->block);
        if (target.seen) {
          target.check = true;
        }
      }
    }
  }
  for (auto block = builder->first_block(); block != nullptr;
       block = block->next) {
    if (!mark_of(block).check) {
      continue;
    }
    // A block holding only fake instructions falls through, so the check
    // lands in the first real successor, still on every cycle through it.
    for (auto b = block; b != nullptr; b = b->next) {
      auto first = b->instr_head;
      for (; first && first->IsFake(); first = first->next) {
      }
      if (first) {
        if (first->GetOpcodeNum() != OPCODE_CHECK_PREEMPT) {
          // Carry the guest address of the safepoint so the backend can record
          // where a fiber last checked in. A fiber that stops yielding is
          // otherwise only locatable by its link register, which points at the
          // last call it made rather than the loop it is stuck in.
          uint32_t guest_address = 0;
          for (auto s = b->instr_head; s; s = s->next) {
            if (s->opcode == &OPCODE_SOURCE_OFFSET_info) {
              guest_address = uint32_t(s->src1.offset);
              break;
            }
          }
          Instr* check = builder->CheckPreempt();
          check->src1.offset = guest_address;
          check->MoveBefore(first);
        }
        break;
      }
    }
  }
  return true;
}

}  // namespace passes
}  // namespace compiler
}  // namespace cpu
}  // namespace xe
