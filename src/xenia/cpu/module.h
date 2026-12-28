/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_MODULE_H_
#define XENIA_CPU_MODULE_H_

#include <functional>
#include <memory>
#include <string>

#include "libretro/core_address_map.h"
#include "xenia/base/mutex.h"
#include "xenia/cpu/function.h"
#include "xenia/cpu/symbol.h"
#include "xenia/memory.h"

namespace xe {
namespace cpu {

class Processor;

class Module {
 public:
  explicit Module(Processor* processor);
  virtual ~Module();

  Memory* memory() const { return memory_; }

  virtual const std::string& name() const = 0;
  virtual bool is_executable() const = 0;

  virtual bool ContainsAddress(uint32_t address);

  // Where the translator reads the instruction at a guest code address from.
  virtual const uint8_t* TranslateCode(uint32_t address) const {
    return memory_->TranslateVirtual<const uint8_t*>(address);
  }

  // Borrow existing metadata without locking, waiting or declaring symbols.
  // All symbol producers must remain quiescent throughout the borrowed use.
  Symbol* LookupSymbolQuiescent(uint32_t address) const;
  virtual Symbol::Status DeclareFunction(uint32_t address,
                                         Function** out_function);
  virtual Symbol::Status DeclareVariable(uint32_t address, Symbol** out_symbol);

  Symbol::Status DefineFunction(Function* symbol);
  Symbol::Status DefineVariable(Symbol* symbol);

  // Drops the symbol at |address| so the next declaration compiles the code
  // there again. The old symbol stays owned here rather than being deleted,
  // because code that is already running still points into it.
  void ForgetSymbol(uint32_t address);

  // Calls |visit(uint32_t address)| for each address with a symbol. It must
  // not declare or forget any.
  template <typename Visit>
  void VisitSymbols(Visit&& visit) {
    auto global_lock = global_critical_region_.Acquire();
    uint32_t cursor = 0;
    while (const xe_address_pair* pair =
               xe_address_map_next(&symbols_, &cursor)) {
      visit(pair->address);
    }
  }
  size_t QuerySymbolCount();

  bool ReadMap(const char* file_name);

  virtual void Precompile() {}

 protected:
  virtual std::unique_ptr<Function> CreateFunction(uint32_t address) = 0;

  Processor* processor_ = nullptr;
  Memory* memory_ = nullptr;

 private:
  Symbol::Status DeclareSymbol(Symbol::Type type, uint32_t address,
                               Symbol** out_symbol);
  Symbol::Status DefineSymbol(Symbol* symbol);

  xe::global_critical_region global_critical_region_;
  // By address, and all there ever were, the latest first.
  xe_address_map symbols_ = {};
  Symbol* last_symbol_ = nullptr;
  size_t symbol_count_ = 0;
};

}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_MODULE_H_
