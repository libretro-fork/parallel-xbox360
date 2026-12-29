/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_PROCESSOR_H_
#define XENIA_CPU_PROCESSOR_H_

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "libretro/core_code_queue.h"
#include "libretro/core_code_ranges.h"
#include "xenia/base/cvar.h"
#include "xenia/base/mutex.h"
#include "xenia/cpu/backend/backend.h"
#include "xenia/cpu/entry_table.h"
#include "xenia/cpu/export_resolver.h"
#include "xenia/cpu/function.h"
#include "xenia/cpu/module.h"
#include "xenia/cpu/ppc/ppc_frontend.h"
#include "xenia/cpu/thread_state.h"
#include "xenia/memory.h"

namespace xe {
namespace cpu {

constexpr fourcc_t kProcessorSaveSignature = make_fourcc("PROC");

class StackWalker;
class XexModule;

enum class Irql : uint32_t {
  PASSIVE = 0,
  APC = 1,
  DISPATCH = 2,
  DPC = 3,
};

class Processor {
 public:
  Processor(Memory* memory, ExportResolver* export_resolver);
  ~Processor();

  Memory* memory() const { return memory_; }
  StackWalker* stack_walker() const { return stack_walker_.get(); }
  ppc::PPCFrontend* frontend() const { return frontend_.get(); }
  backend::Backend* backend() const { return backend_.get(); }
  ExportResolver* export_resolver() const { return export_resolver_; }

  bool Setup(std::unique_ptr<backend::Backend> backend);

  bool AddModule(std::unique_ptr<Module> module);
  // Deletes it. Another one can have its name, as a title's update has.
  void RemoveModule(const Module* removed);
  Module* GetModule(const std::string_view name);
  // Calls |visit(Module*)| for each loaded one until it returns true, under the
  // global lock.
  template <typename Visit>
  void FindModule(Visit&& visit) {
    auto global_lock = global_critical_region_.Acquire();
    for (const auto& module : modules_) {
      if (visit(module.get())) {
        return;
      }
    }
  }

  Module* builtin_module() const { return builtin_module_; }
  Function* DefineBuiltin(const std::string_view name,
                          BuiltinFunction::Handler handler, void* arg0,
                          void* arg1);

  // Runs for a guest sc before the default handling, true if it handled it.
  using SyscallHook = bool (*)(ppc::PPCContext* context);
  SyscallHook syscall_hook() const { return syscall_hook_.load(); }
  void set_syscall_hook(SyscallHook hook) { syscall_hook_.store(hook); }

  // Runs for a guest call to an address with no guest code, where the
  // instruction fetch faults. Returns the address the guest moved the call to,
  // or 0 if it didn't move it.
  using CodeFaultHook = uint32_t (*)(ppc::PPCContext* context,
                                     uint32_t address);
  CodeFaultHook code_fault_hook() const { return code_fault_hook_.load(); }
  void set_code_fault_hook(CodeFaultHook hook) { code_fault_hook_.store(hook); }

  // Lets guest code run from committed memory that no module claims.
  void EnableDynamicCode();
  bool dynamic_code_enabled() const {
    return dynamic_code_enabled_.load(std::memory_order_relaxed);
  }
  // Makes dynamic code compiled after this call keep every context store, so a
  // guest handler sees current registers for a faulting access.
  void KeepDynamicCodeContextStores() {
    keep_dynamic_context_stores_.store(true, std::memory_order_relaxed);
  }
  bool KeepsContextStores(const Module* module) const {
    return keep_dynamic_context_stores_.load(std::memory_order_relaxed) &&
           module && module == dynamic_code_module_.get();
  }

  Function* QueryFunction(uint32_t address);
  // The machine code of an instruction inside a compiled function, for landing
  // on it, or 0. A function's first instruction is none: that would skip its
  // prolog.
  uintptr_t FindCodeInside(uint32_t address);
  void RemoveFunctionByAddress(uint32_t address);
  // Forgets code compiled from [address, address + length), so the next call
  // into it compiles what the guest has since written there, and records the
  // range as the extent of the code the guest wrote.
  void InvalidateCodeRange(uint32_t address, uint32_t length);
  // Changes whenever compiled code may have been dropped. A function resolved
  // before a change may have been dropped before it could be cached.
  uint64_t code_sweep_count() const { return code_sweep_count_.load(); }

  // The exclusive end of the swept range an address falls in, or 0 for none.
  uint32_t SweptCodeEnd(uint32_t address);

  Function* LookupFunction(uint32_t address);
  Module* LookupModule(uint32_t address);
  // Existing imports only; no allocation, declaration, locks or host waits.
  // The caller stops all module/symbol producers for the entire borrowed use.
  Function* LookupImportQuiescent(uint32_t address) const;
  Function* LookupFunction(Module* module, uint32_t address);
  Function* ResolveFunction(uint32_t address);
  // Resolves all that is in the queue, on as many threads as there are
  // processors, and returns how many could be. |expand| can add more to it from
  // each function that was.
  using ExpandCallback = void (*)(void* context, Function* function,
                                  xe_code_queue* queue);
  size_t ResolveQueued(xe_code_queue* queue, ExpandCallback expand,
                       void* context);

  bool Execute(ThreadState* thread_state, uint32_t address);
  bool ExecuteRaw(ThreadState* thread_state, uint32_t address);
  uint64_t Execute(ThreadState* thread_state, uint32_t address, uint64_t args[],
                   size_t arg_count);

  bool Save(ByteStream* stream);
  bool Restore(ByteStream* stream);

  bool GuestAtomicCAS32(ppc::PPCContext* context, uint32_t old_value,
                        uint32_t new_value, uint32_t guest_address);

 private:
  bool DemandFunction(Function* function);

  Memory* memory_ = nullptr;
  std::unique_ptr<StackWalker> stack_walker_;

  std::unique_ptr<ppc::PPCFrontend> frontend_;
  std::unique_ptr<backend::Backend> backend_;
  ExportResolver* export_resolver_ = nullptr;

  EntryTable entry_table_;
  xe::global_critical_region global_critical_region_;
  std::vector<std::unique_ptr<Module>> modules_;
  Module* builtin_module_ = nullptr;
  uint32_t next_builtin_address_ = 0xFFFF0000u;
  // Consulted after modules_, so a loaded module always takes precedence.
  std::unique_ptr<Module> dynamic_code_module_;
  std::atomic<bool> dynamic_code_enabled_{false};
  std::atomic<bool> keep_dynamic_context_stores_{false};
  std::atomic<SyscallHook> syscall_hook_{nullptr};
  std::atomic<CodeFaultHook> code_fault_hook_{nullptr};

  // Code can be written through one address and run through another, so swept
  // ranges are keyed by physical address where there is one. This bit keeps
  // those keys apart from plain virtual addresses.
  static constexpr uint64_t kPhysicalCodeKey = 0x100000000ull;
  void RecordSweptCode(uint32_t address, uint32_t length);
  uint64_t CodeRangeKey(uint32_t address);
  // Swept code ranges by key. Guarded with the global lock.
  xe_code_spans swept_code_ranges_ = {};
  // Dynamic code can be written through one name and compiled under another
  // and a sweep finds what was compiled from its memory by key. Each piece lies
  // in one 4 KB page, since the next page can be anywhere physically.
  void RecordDynamicCode(const Function* function);
  // Guarded with the global lock.
  xe_code_pieces dynamic_code_pieces_ = {};
  // Calls |callback(key, end_key)| for the part of [start, end) in each 4 KB
  // page, or of the code |function| was compiled from.
  template <typename Callback>
  void ForEachCodePiece(uint64_t start, uint64_t end, Callback&& callback);
  template <typename Callback>
  void ForEachCodePiece(const Function* function, Callback&& callback);

  // Bumped by each sweep before it drops anything, and by a compile dropped as
  // it publishes.
  std::atomic<uint64_t> code_sweep_count_{0};
  // A compile reads the code outside the lock, and a sweep in the meantime
  // can't find it to drop. So the sweep count at the start of each compile of
  // dynamic code in flight is kept, and the key ranges swept since the oldest
  // of them, which the compile checks its own code against before it
  // publishes. Guarded with the global lock.
  xe_code_compiles compiles_;
  // Starts a compile, returning the count it starts at. The caller holds the
  // global lock.
  uint64_t BeginCompile();
  // Whether a sweep after |sweep_count| covered the code |function| was
  // compiled from.
  bool SweptSince(const Function* function, uint64_t sweep_count);

  Irql irql_;
};

}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_PROCESSOR_H_
