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
  auto global_lock = global_critical_region_.Acquire();
  Entry* entry = xe_code_entry_find(&entries_, address);
  // TODO(benvanik): wait if needed?
  return entry && entry->status == kEntryReady ? entry : nullptr;
}

EntryStatus EntryTable::GetOrCreate(uint32_t address, Entry** out_entry) {
  // TODO(benvanik): replace with a map with wait-free for find.
  // https://github.com/facebook/folly/blob/master/folly/AtomicHashMap.h

  auto global_lock = global_critical_region_.Acquire();

  Entry* entry = xe_code_entry_find(&entries_, address);
  EntryStatus status;
  if (entry) {
    // Compiles run outside the lock, so another caller can land here. It
    // is parked until MarkReady or MarkFailed says a compile is done, and
    // looks again: woken for any entry, it goes back to sleep for its own.
    while (entry->status == kEntryCompiling) {
      global_lock.unlock();
      if (compiled_ready_) {
        const int key = retro_eventcount_prepare_wait(&compiled_);
        global_lock.lock();
        const bool compiling = entry->status == kEntryCompiling;
        global_lock.unlock();
        if (compiling) {
          retro_eventcount_commit_wait(&compiled_, key);
        } else {
          retro_eventcount_cancel_wait(&compiled_);
        }
      } else {
        // No eventcount to be had: as before it.
        xe::threading::Sleep(std::chrono::microseconds(10));
      }
      global_lock.lock();
    }
    status = EntryStatus(entry->status);
  } else {
    // Create and return for initialization.
    entry = xe_code_entry_add(&entries_, address);
    if (entry) {
      entry->status = kEntryCompiling;
      status = kEntryNew;
    } else {
      status = kEntryFailed;
    }
  }
  global_lock.unlock();
  *out_entry = entry;
  return status;
}

void EntryTable::MarkReady(Entry* entry, Function* function,
                           uint32_t end_address) {
  auto global_lock = global_critical_region_.Acquire();
  entry->function = function;
  entry->status = kEntryReady;
  // Whoever waits for this compile reads the status under the lock held
  // here, after this or not at all.
  if (compiled_ready_) {
    retro_eventcount_notify(&compiled_);
  }
  // A sweep could not find it without memory for that, so the next call has to
  // compile it again.
  if (!xe_code_entry_ready(&entries_, entry, end_address)) {
    xe_code_entry_remove(&entries_, entry->address);
  }
}

void EntryTable::MarkFailed(Entry* entry) {
  auto global_lock = global_critical_region_.Acquire();
  entry->status = kEntryFailed;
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
