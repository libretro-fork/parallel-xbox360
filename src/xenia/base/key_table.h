/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_KEY_TABLE_H_
#define XENIA_BASE_KEY_TABLE_H_

#include <new>
#include <type_traits>
#include <utility>

#include "libretro/core_key_table.h"

namespace xe {

// The types of a libretro/core_key_table.h. All bytes of keys are compared, so
// all of one have to be set, padding too. Values stay where they are until they
// are removed, and what they point to is the user's to destroy.
template <typename Key, typename Value>
class KeyTable {
  static_assert(sizeof(Key) <= XE_KEY_WORDS * 4);
  static_assert(std::is_standard_layout_v<Key>);
  static_assert(std::is_trivially_destructible_v<Value>);
  static_assert(alignof(Value) <= 8);

 public:
  KeyTable() { xe_key_table_init(&table_, sizeof(Key), sizeof(Value)); }
  ~KeyTable() { Clear(); }
  KeyTable(const KeyTable&) = delete;
  KeyTable& operator=(const KeyTable&) = delete;

  uint32_t count() const { return table_.count; }
  // Null if there is none.
  Value* Find(const Key& key) const {
    return static_cast<Value*>(xe_key_find(&table_, &key));
  }
  // The next Add cannot fail after it.
  bool Reserve() { return xe_key_table_reserve(&table_); }
  // For a key there is no value for. Null without memory.
  Value* Add(const Key& key, const Value& value) { return Emplace(key, value); }
  // Made where it stays, for one that cannot be copied.
  template <typename... Args>
  Value* Emplace(const Key& key, Args&&... args) {
    void* const added = xe_key_add(&table_, &key);
    return added ? new (added) Value(std::forward<Args>(args)...) : nullptr;
  }
  void Remove(Value* value) { xe_key_remove(&table_, value); }
  // From a cursor of 0 to null. The value it gave may be removed.
  Value* Next(uint32_t& cursor) const {
    return static_cast<Value*>(xe_key_next(&table_, &cursor));
  }
  const Key& KeyOf(const Value* value) const {
    return *static_cast<const Key*>(xe_key_of(&table_, value));
  }
  void Clear() { xe_key_table_free(&table_); }

 private:
  xe_key_table table_;
};

}  // namespace xe

#endif  // XENIA_BASE_KEY_TABLE_H_
