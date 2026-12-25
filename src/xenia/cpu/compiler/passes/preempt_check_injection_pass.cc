/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/compiler/passes/preempt_check_injection_pass.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "xenia/base/cvar.h"
#include "xenia/cpu/function.h"
#include "xenia/cpu/hir/hir_builder.h"
#include "xenia/cpu/hir/label.h"
#include "xenia/cpu/ppc/ppc_context.h"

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

namespace {

// Where a block's place in the function, and what it gets, are kept.
struct Mark {
  Block* block;
  bool seen;
  bool check;
  bool idle_head;    // counts turns
  bool idle_look;    // see CHECK_PREEMPT_IDLE_LOOK
  bool ends_idling;  // sets the count back
  // On an idle way, and where the last of those leaves the block: past its end,
  // or by a branch, after which the block goes on with something else.
  bool on_idle_way;
  bool idle_past_end;
  const Instr* idle_branch;
};

struct Marks {
  Mark* marks;
  size_t size;

  // The block's mark, made on first asking. The table is never more than half
  // full, so the walk always ends.
  Mark& of(Block* block) const {
    size_t at = (reinterpret_cast<uintptr_t>(block) >> 4) * 0x9E3779B1u;
    for (;; ++at) {
      Mark& mark = marks[at & (size - 1)];
      if (!mark.block) {
        mark.block = block;
      }
      if (mark.block == block) {
        return mark;
      }
    }
  }
};

// The ways round a loop on which nothing is changed. Only loops of a few
// blocks: one that looks whether there is something to do is short.
class IdleWays {
 public:
  IdleWays(Arena* arena, Marks marks)
      : marks_(marks),
        steps_(static_cast<Step*>(
            arena->Alloc(sizeof(Step) * kMaxBlocks, alignof(Step)))) {}

  // Marks the blocks of every such way from `head` back to it.
  bool Find(Block* head) {
    head_ = head;
    visits_ = 0;
    look_ = false;
    return Visit(head, 0);
  }
  // Whether one of those last found needs CHECK_PREEMPT_IDLE_LOOK.
  bool look() const { return look_; }

 private:
  static constexpr uint32_t kMaxBlocks = 6;
  static constexpr uint32_t kMaxVisits = 32;
  static constexpr size_t kContextWords = (sizeof(ppc::PPCContext) + 63) / 64;
  struct Step {
    Block* block;
    const Instr* branch;  // left by, or null past the end
    bool look;            // called something or wrote the stack so far
    // By the first byte of what is in the context: read before it was written
    // in this turn, and written.
    uint64_t reads[kContextWords];
    uint64_t writes[kContextWords];
  };

  // Whether an address is the stack pointer or a little from it.
  static bool IsOnStack(const Value* address) {
    for (int i = 0; i < 4 && address && address->def; ++i) {
      const Instr* def = address->def;
      switch (def->opcode->num) {
        case OPCODE_LOAD_CONTEXT:
          return def->src1.offset == offsetof(ppc::PPCContext, r[1]);
        case OPCODE_ADD:
          address =
              def->src1.value->IsConstant() ? def->src2.value : def->src1.value;
          break;
        case OPCODE_ASSIGN:
        case OPCODE_TRUNCATE:
        case OPCODE_ZERO_EXTEND:
          address = def->src1.value;
          break;
        default:
          return false;
      }
    }
    return false;
  }

  // Whether what the instruction does may be no change after all.
  static bool NeedsLook(const Instr* i) {
    switch (i->opcode->num) {
      case OPCODE_CALL:
      case OPCODE_CALL_INDIRECT:
        return !(i->flags & CALL_TAIL);
      case OPCODE_STORE:
      case OPCODE_STORE_OFFSET:
        return IsOnStack(i->src1.value);
      default:
        return false;
    }
  }

  // Whether the instruction leaves memory and other threads alone. One that
  // does not and is taken for one that does costs a moment of the processor
  // and nothing else.
  static bool ChangesNothing(const Instr* i) {
    switch (i->opcode->num) {
      case OPCODE_BRANCH:
      case OPCODE_BRANCH_TRUE:
      case OPCODE_BRANCH_FALSE:
      case OPCODE_LOAD:
      case OPCODE_LOAD_OFFSET:
      case OPCODE_LOAD_MMIO:
      case OPCODE_LVL:
      case OPCODE_LVR:
      case OPCODE_MEMORY_BARRIER:
      case OPCODE_LOAD_BARRIER:
      case OPCODE_CHECK_PREEMPT:
        return true;
      case OPCODE_CALL:
        // Taking a lock to look, and giving it back.
        return !(i->flags & CALL_TAIL) && i->src1.symbol->is_guest() &&
               static_cast<const GuestFunction*>(i->src1.symbol)
                       ->lock_operation() != 0;
      case OPCODE_STORE_LOCAL:
        return false;
      default:
        return !(i->opcode->flags & (OPCODE_FLAG_BRANCH | OPCODE_FLAG_MEMORY |
                                     OPCODE_FLAG_VOLATILE));
    }
  }

  bool Visit(Block* block, uint32_t depth) {
    if (depth == kMaxBlocks || ++visits_ > kMaxVisits) {
      return false;
    }
    for (uint32_t i = 0; i < depth; ++i) {
      if (steps_[i].block == block) {
        return false;
      }
    }
    Step& step = steps_[depth];
    if (depth) {
      step = steps_[depth - 1];
    } else {
      std::memset(&step, 0, sizeof(step));
    }
    step.block = block;
    // A block goes on after a conditional branch, so what comes later in it is
    // not on the way that takes the branch.
    bool found = false;
    for (const Instr* i = block->instr_head; i; i = i->next) {
      if (!ChangesNothing(i)) {
        if (!NeedsLook(i)) {
          return found;
        }
        step.look = true;
      }
      const size_t at = static_cast<size_t>(i->src1.offset);
      if (i->opcode == &OPCODE_LOAD_CONTEXT_info) {
        if (!(step.writes[at / 64] >> (at % 64) & 1)) {
          step.reads[at / 64] |= uint64_t(1) << (at % 64);
        }
      } else if (i->opcode == &OPCODE_STORE_CONTEXT_info) {
        step.writes[at / 64] |= uint64_t(1) << (at % 64);
      } else if (const Label* label = i->BranchLabel()) {
        step.branch = i;
        if (label->block) {
          found |= Follow(label->block, depth);
        }
        if (i->opcode == &OPCODE_BRANCH_info) {
          return found;
        }
      }
    }
    step.branch = nullptr;
    if (block->next) {
      found |= Follow(block->next, depth);
    }
    return found;
  }

  bool Follow(Block* to, uint32_t depth) {
    if (to != head_) {
      return Visit(to, depth + 1);
    }
    // Round. What a turn reads must be what it found in the one before it: a
    // walk along a list or a count is no waiting.
    const Step& last = steps_[depth];
    for (size_t i = 0; i < kContextWords; ++i) {
      if (last.reads[i] & last.writes[i]) {
        return false;
      }
    }
    look_ |= last.look;
    for (uint32_t i = 0; i <= depth; ++i) {
      const Step& step = steps_[i];
      Mark& mark = marks_.of(step.block);
      mark.on_idle_way = true;
      if (!step.branch) {
        mark.idle_past_end = true;
      } else {
        const Instr* later = mark.idle_branch;
        while (later && later != step.branch) {
          later = later->next;
        }
        if (!mark.idle_branch || later) {
          mark.idle_branch = step.branch;
        }
      }
    }
    return true;
  }

  Marks marks_;
  Step* steps_;
  Block* head_ = nullptr;
  uint32_t visits_ = 0;
  bool look_ = false;
};

void StartCountAgain(HIRBuilder* builder, Instr* before) {
  builder->StoreContext(offsetof(ppc::PPCContext, idle_turns),
                        builder->LoadZeroInt8());
  builder->last_instr()->MoveBefore(before);
}

}  // namespace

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
  size_t block_count = 0;
  for (auto block = builder->first_block(); block != nullptr;
       block = block->next) {
    ++block_count;
  }
  size_t table_size = 16;
  while (table_size < block_count * 2) {
    table_size *= 2;
  }
  Marks marks;
  marks.size = table_size;
  marks.marks = static_cast<Mark*>(
      scratch_arena()->Alloc(table_size * sizeof(Mark), alignof(Mark)));
  std::memset(marks.marks, 0, table_size * sizeof(Mark));
  bool loops = false;
  marks.of(builder->first_block()).check = true;
  for (auto block = builder->first_block(); block != nullptr;
       block = block->next) {
    marks.of(block).seen = true;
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
        Mark& target = marks.of(label->block);
        if (target.seen) {
          target.check = true;
          target.idle_head = true;
          loops = true;
        }
      }
    }
  }
  if (loops) {
    IdleWays ways(scratch_arena(), marks);
    for (auto block = builder->first_block(); block; block = block->next) {
      Mark& mark = marks.of(block);
      mark.idle_head = mark.idle_head && ways.Find(block);
      mark.idle_look = mark.idle_head && ways.look();
    }
    for (auto block = builder->first_block(); block; block = block->next) {
      const Mark& mark = marks.of(block);
      if (!mark.on_idle_way) {
        continue;
      }
      // Every way off it starts the count again.
      const Instr* const end = mark.idle_past_end ? nullptr : mark.idle_branch;
      for (const Instr* instr = block->instr_head; instr;
           instr = instr == end ? nullptr : instr->next) {
        const Label* label = instr->BranchLabel();
        if (label && label->block && !marks.of(label->block).on_idle_way) {
          marks.of(label->block).ends_idling = true;
        }
      }
      if (end && end->opcode != &OPCODE_BRANCH_info) {
        if (end->next) {
          StartCountAgain(builder, end->next);
        } else if (block->next && !marks.of(block->next).on_idle_way) {
          marks.of(block->next).ends_idling = true;
        }
      }
    }
  }
  for (auto block = builder->first_block(); block != nullptr;
       block = block->next) {
    const Mark& mark = marks.of(block);
    if (mark.ends_idling) {
      const Block* b = block;
      while (b && !b->instr_head) {
        b = b->next;
      }
      if (b) {
        StartCountAgain(builder, b->instr_head);
      }
    }
    if (!mark.check) {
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
          if (mark.idle_head) {
            check->flags |= CHECK_PREEMPT_IDLE_TURN;
            if (mark.idle_look) {
              check->flags |= CHECK_PREEMPT_IDLE_LOOK;
            }
          }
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
