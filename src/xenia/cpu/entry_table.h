/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CPU_ENTRY_TABLE_H_
#define XENIA_CPU_ENTRY_TABLE_H_

#include <rthreads/retro_eventcount.h>

#include "libretro/core_code_entries.h"
#include "xenia/base/mutex.h"

namespace xe {
namespace cpu {

class Function;

// Its function is a Function, its status one of these. It stays allocated once
// deleted: code that is already running holds pointers into it, and only the
// next lookup needs to miss.
typedef xe_code_entry Entry;
enum EntryStatus : int {
  kEntryNew = 0,
  kEntryCompiling,
  kEntryReady,
  kEntryFailed,
};

class EntryTable {
 public:
  EntryTable();
  ~EntryTable();

  Entry* Get(uint32_t address);
  // Without memory for it, kEntryFailed and a null entry.
  EntryStatus GetOrCreate(uint32_t address, Entry** out_entry);
  // Publishes the result of compiling `entry` (obtained via GetOrCreate
  // returning kEntryNew) under the same lock GetOrCreate's wait uses to
  // read entry->status. Callers must go through these instead of writing
  // entry->status/function/end_address directly -- unsynchronized writes here
  // raced against the lock-protected reads in GetOrCreate's wait, so a
  // waiting thread on a weak memory model (e.g. Apple Silicon) could observe
  // kEntryReady before entry->function was actually visible, returning a
  // stale/torn function pointer.
  void MarkReady(Entry* entry, Function* function, uint32_t end_address);
  void MarkFailed(Entry* entry);
  void Delete(uint32_t address);
  // Drops every ready entry overlapping [start, end] and calls
  // |visit(Function*)| for each, so the caller can let their modules forget
  // them too. It must not change the table.
  template <typename Visit>
  void DeleteRange(uint32_t start, uint32_t end, Visit&& visit) {
    VisitRange(start, end, true, visit);
  }
  // Calls |visit(Function*)| for each with an instruction at the address.
  template <typename Visit>
  void FindWithAddress(uint32_t address, Visit&& visit) {
    VisitRange(address, address, false, visit);
  }

 private:
  xe::global_critical_region global_critical_region_;
  template <typename Visit>
  void VisitRange(uint32_t start, uint32_t end, bool take, Visit& visit) {
    auto global_lock = global_critical_region_.Acquire();
    xe_code_entries_in(
        &entries_, start, end, take,
        [](void* context, Entry* entry) {
          (*static_cast<Visit*>(context))(
              static_cast<Function*>(entry->function));
        },
        &visit);
  }
  xe_code_entries entries_ = {};
  // Notified when any compile ends; GetOrCreate parks on it for one that
  // another thread has under way.
  retro_eventcount_t compiled_;
  bool compiled_ready_ = false;
};

}  // namespace cpu
}  // namespace xe

#endif  // XENIA_CPU_ENTRY_TABLE_H_
