/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_COMPILER_PASSES_PREEMPT_CHECK_INJECTION_PASS_H_
#define XENIA_CPU_COMPILER_PASSES_PREEMPT_CHECK_INJECTION_PASS_H_

#include "xenia/cpu/compiler/compiler_pass.h"

namespace xe {
namespace cpu {
namespace compiler {
namespace passes {

// Prepends a preemption safepoint to the entry block and every back-edge
// target when the guest scheduler is on. The x64 and a64 emitters lower it.
//
// Titles have threads that never wait: they take a lock, see nothing to do,
// give it back and go round again. On the console such a thread has a processor
// to itself; here it takes one from the threads it waits for. A way round a
// loop that changes nothing it reads is found here, and its head marked
// CHECK_PREEMPT_IDLE_TURN: the turns are counted in the context, and after
// enough in a row the host may give the processor to another thread. Where a
// way through the loop leaves that one, the count starts again.
//
// Where the way calls functions or writes the stack, as the Direct3D library's
// wait for the GPU does, the compiler cannot tell a wait from work. Such a head
// is marked CHECK_PREEMPT_IDLE_LOOK as well, and idle_look_handler decides, by
// whether a turn leaves the registers and the stack as they were.
class PreemptCheckInjectionPass : public CompilerPass {
 public:
  PreemptCheckInjectionPass();
  ~PreemptCheckInjectionPass() override;

  bool Run(hir::HIRBuilder* builder) override;
};

}  // namespace passes
}  // namespace compiler
}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_COMPILER_PASSES_PREEMPT_CHECK_INJECTION_PASS_H_
