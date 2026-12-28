/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_SYMBOL_H_
#define XENIA_CPU_SYMBOL_H_

#include <atomic>
#include <cstdint>
#include <string>

namespace xe {
namespace cpu {

class Module;

class Symbol {
 public:
  enum class Type {
    kFunction,
    kVariable,
  };

  enum class Status {
    kNew,
    kDeclaring,
    kDeclared,
    kDefining,
    kDefined,
    kFailed,
  };

  Symbol(Type type, Module* module, uint32_t address)
      : type_(type), module_(module), address_(address) {}
  virtual ~Symbol() = default;

  // The one its module declared before it.
  Symbol* previous = nullptr;

  Type type() const { return type_; }
  Module* module() const { return module_; }
  Status status() const { return status_.load(); }
  // Leaving kDeclaring or kDefining wakes whoever waits for this symbol in
  // Module's lookups; they are set without the lock those hold.
  void set_status(Status value) {
    status_.store(value);
    if (value != Status::kDeclaring && value != Status::kDefining) {
      StatusSettled();
    }
  }
  // Parks while this symbol's status is |busy|, kDeclaring or kDefining, to
  // be called again until it is not. No lock may be held.
  void WaitWhile(Status busy) const;
  uint32_t address() const { return address_; }

  const std::string& name() const { return name_; }
  void set_name(const std::string_view value) { name_ = value; }

 protected:
  Type type_ = Type::kVariable;
  Module* module_ = nullptr;
  static void StatusSettled();

  std::atomic<Status> status_{Status::kDefining};
  uint32_t address_ = 0;

  std::string name_;
};

}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_SYMBOL_H_
