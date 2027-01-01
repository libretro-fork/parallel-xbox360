/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/entry_table.h"

#include "xenia/base/profiling.h"
#include "xenia/base/threading.h"

namespace xe {
namespace cpu {

EntryTable::EntryTable() {
  compiled_ready_ = retro_eventcount_init(&compiled_);
}

EntryTable::~EntryTable() {
  {
    auto global_lock = global_critical_region_.Acquire();
    xe_code_entries_free(&entries_);
  }
  if (compiled_ready_) {
    retro_eventcount_free(&compiled_);
  }
}

Entry* EntryTable::Get(uint32_t address) {
  Entry* entry = xe_code_entry_find(&entries_, address);
  if (!entry) {
    // It may have been missed while others were added or taken out.
    auto global_lock = global_critical_region_.Acquire();
    entry = xe_code_entry_find(&entries_, address);
  }
  // TODO(benvanik): wait if needed?
  return entry && retro_atomic_load_acquire_int(&entry->status) == kEntryReady
             ? entry
             : nullptr;
}

EntryStatus EntryTable::GetOrCreate(uint32_t address, Entry** out_entry) {
  Entry* entry = xe_code_entry_find(&entries_, address);
  if (!entry) {
    auto global_lock = global_critical_region_.Acquire();
    entry = xe_code_entry_find(&entries_, address);
    if (!entry) {
      // Create and return for initialization.
      *out_entry = entry = xe_code_entry_add(&entries_, address);
      if (!entry) {
        return kEntryFailed;
      }
      retro_atomic_store_release_int(&entry->status, kEntryCompiling);
      return kEntryNew;
    }
  }
  *out_entry = entry;
  // Another caller can be compiling it. Woken for any entry, this one goes back
  // to sleep for its own.
  for (;;) {
    // It is new until the one that added it has said that it compiles it.
    int status = retro_atomic_load_acquire_int(&entry->status);
    if (status != kEntryCompiling && status != kEntryNew) {
      return EntryStatus(status);
    }
    if (!compiled_ready_) {
      // No eventcount to be had.
      xe::threading::SleepUs(10);
      continue;
    }
    const int key = retro_eventcount_prepare_wait(&compiled_);
    status = retro_atomic_load_acquire_int(&entry->status);
    if (status == kEntryCompiling || status == kEntryNew) {
      retro_eventcount_commit_wait(&compiled_, key);
    } else {
      retro_eventcount_cancel_wait(&compiled_);
    }
  }
}

void EntryTable::MarkReady(Entry* entry, Function* function,
                           uint32_t end_address) {
  {
    auto global_lock = global_critical_region_.Acquire();
    entry->function = function;
    // A sweep could not find it without memory for that, so the next call has
    // to compile it again.
    if (!xe_code_entry_ready(&entries_, entry, end_address)) {
      xe_code_entry_remove(&entries_, entry->address);
    }
    retro_atomic_store_release_int(&entry->status, kEntryReady);
  }
  if (compiled_ready_) {
    retro_eventcount_notify(&compiled_);
  }
}

void EntryTable::MarkFailed(Entry* entry) {
  retro_atomic_store_release_int(&entry->status, kEntryFailed);
  if (compiled_ready_) {
    retro_eventcount_notify(&compiled_);
  }
}

void EntryTable::Delete(uint32_t address) {
  auto global_lock = global_critical_region_.Acquire();
  xe_code_entry_remove(&entries_, address);
}

}  // namespace cpu
}  // namespace xe
