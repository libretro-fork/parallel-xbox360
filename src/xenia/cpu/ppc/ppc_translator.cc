/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <atomic>

#include "xenia/base/logging.h"

#include "xenia/cpu/ppc/ppc_translator.h"

#include "xenia/base/assert.h"
#include "xenia/base/cvar.h"
#include "xenia/base/memory.h"
#include "xenia/base/profiling.h"
#include "xenia/base/reset_scope.h"
#include "xenia/base/string.h"
#include "xenia/cpu/compiler/compiler_passes.h"
#include "xenia/cpu/cpu_flags.h"
#include "xenia/cpu/ppc/ppc_frontend.h"
#include "xenia/cpu/ppc/ppc_hir_builder.h"
#include "xenia/cpu/ppc/ppc_scanner.h"
#include "xenia/cpu/processor.h"
#include "xenia/cpu/xex_module.h"

DEFINE_bool(disable_context_promotion, false,
            "Disables Context Promotion optimizations, this may be needed for "
            "some sports games, but will reduce performance.",
            "CPU");

namespace xe {
namespace cpu {
namespace ppc {

using xe::cpu::backend::Backend;
using xe::cpu::compiler::Compiler;
namespace passes = xe::cpu::compiler::passes;

PPCTranslator::PPCTranslator(PPCFrontend* frontend) : frontend_(frontend) {
  Backend* backend = frontend->processor()->backend();

  scanner_.reset(new PPCScanner(frontend));
  builder_.reset(new PPCHIRBuilder(frontend));
  compiler_.reset(new Compiler(frontend->processor()));
  assembler_ = backend->CreateAssembler();
  assembler_->Initialize();

  bool validate = cvars::validate_hir;

  // Merge blocks early. This will let us use more context in other passes.
  // The CFG is required for simplification and dirtied by it.
  compiler_->AddPass(std::make_unique<passes::ControlFlowAnalysisPass>());
  compiler_->AddPass(std::make_unique<passes::ControlFlowSimplificationPass>());

  // Preemption safepoints for the guest scheduler. No-op when it is off.
  compiler_->AddPass(std::make_unique<passes::PreemptCheckInjectionPass>());

  // Passes are executed in the order they are added. Multiple of the same
  // pass type may be used.

  // Disable context promotion for debug, otherwise register changes won't apply
  // correctly
  {
    // The pass list is fixed when a translator is built from the pool, so
    // report what this one actually got.
    static std::atomic<bool> reported{false};
    bool expected = false;
    if (reported.compare_exchange_strong(expected, true)) {
      XELOGI("PPCTranslator: context promotion {}",
             cvars::disable_context_promotion ? "DISABLED" : "ENABLED");
    }
  }
  if (!cvars::disable_context_promotion) {
    if (validate) {
      compiler_->AddPass(std::make_unique<passes::ValidationPass>());
    }

    compiler_->AddPass(std::make_unique<passes::ContextPromotionPass>());

    if (validate) {
      compiler_->AddPass(std::make_unique<passes::ValidationPass>());
    }
  }
  // Grouped simplification + constant propagation.
  // Loops until no changes are made.
  auto sap = std::make_unique<passes::ConditionalGroupPass>();
  sap->AddPass(std::make_unique<passes::SimplificationPass>());
  if (validate) {
    sap->AddPass(std::make_unique<passes::ValidationPass>());
  }
  sap->AddPass(std::make_unique<passes::ConstantPropagationPass>());
  if (validate) {
    sap->AddPass(std::make_unique<passes::ValidationPass>());
  }
  compiler_->AddPass(std::move(sap));

  if (backend->machine_info()->supports_extended_load_store) {
    // Backend supports the advanced LOAD/STORE instructions.
    // These will save us a lot of HIR opcodes.
    compiler_->AddPass(
        std::make_unique<passes::MemorySequenceCombinationPass>());
    if (validate) {
      compiler_->AddPass(std::make_unique<passes::ValidationPass>());
    }
  }
  compiler_->AddPass(std::make_unique<passes::SimplificationPass>());
  if (validate) {
    compiler_->AddPass(std::make_unique<passes::ValidationPass>());
  }
  // compiler_->AddPass(std::make_unique<passes::DeadStoreEliminationPass>());
  // if (validate)
  // compiler_->AddPass(std::make_unique<passes::ValidationPass>());
  // After context promotion, which turned same-block CR loads into SSA uses,
  // so only reads that cross blocks keep a CR store live.
  compiler_->AddPass(std::make_unique<passes::DeadCRStoreEliminationPass>());
  compiler_->AddPass(std::make_unique<passes::DeadCodeEliminationPass>());
  if (validate) {
    compiler_->AddPass(std::make_unique<passes::ValidationPass>());
  }

  //// Removes all unneeded variables. Try not to add new ones after this.
  // (A value reduction pass ran here upstream, disabled.)
  // if (validate) compiler_->AddPass(new passes::ValidationPass());

  // Register allocation for the target backend.
  // Will modify the HIR to add loads/stores.
  // This should be the last pass before finalization, as after this all
  // registers are assigned and ready to be emitted.
  compiler_->AddPass(std::make_unique<passes::RegisterAllocationPass>(
      backend->machine_info()));
  if (validate) {
    compiler_->AddPass(std::make_unique<passes::ValidationPass>());
  }

  // Must come last. The HIR is not really HIR after this.
  compiler_->AddPass(std::make_unique<passes::FinalizationPass>());
}

PPCTranslator::~PPCTranslator() = default;

class HirBuilderScope {
  PPCHIRBuilder* builder_;

 public:
  HirBuilderScope(PPCHIRBuilder* builder) : builder_(builder) {
    builder_->MakeCurrent();
  }

  ~HirBuilderScope() {
    if (builder_) {
      builder_->RemoveCurrent();
    }
  }
};
bool PPCTranslator::Translate(GuestFunction* function) {
  SCOPE_profile_cpu_f("cpu");
  HirBuilderScope hir_build_scope{builder_.get()};
  // Reset() all caching when we leave.
  xe::make_reset_scope(builder_);
  xe::make_reset_scope(compiler_);
  xe::make_reset_scope(assembler_);

  // Scan the function to find its extents.
  if (!scanner_->Scan(function)) {
    return false;
  }

  // Emit function.
  if (!builder_->Emit(function)) {
    return false;
  }

  // Compile/optimize/etc.
  if (!compiler_->Compile(builder_.get())) {
    return false;
  }

  // Assemble to backend machine code.
  if (!assembler_->Assemble(function, builder_.get())) {
    return false;
  }

  return true;
}
void PPCTranslator::Reset() { builder_->ResetPools(); }

}  // namespace ppc
}  // namespace cpu
}  // namespace xe
