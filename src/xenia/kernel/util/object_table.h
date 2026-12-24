/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_UTIL_OBJECT_TABLE_H_
#define XENIA_KERNEL_UTIL_OBJECT_TABLE_H_

#include <string>
#include <unordered_map>
#include <vector>

#include "xenia/base/mutex.h"
#include "xenia/base/string_key.h"
#include "xenia/kernel/xobject.h"
#include "libretro/core_handle_table.h"
#include "libretro/core_native_objects.h"
#include "xenia/xbox.h"

namespace xe {
class ByteStream;
}  // namespace xe

namespace xe {
namespace kernel {
namespace util {

class ObjectTable {
 public:
  ObjectTable();
  ~ObjectTable();

  void Reset();

  // force_guest_handle puts a host object's new handle in the guest table, for
  // the paths that hand one to the guest.
  X_STATUS AddHandle(XObject* object, X_HANDLE* out_handle,
                     bool force_guest_handle = false);
  X_STATUS DuplicateHandle(X_HANDLE orig, X_HANDLE* out_handle);
  // |count| more references to the handle, or none when that is more than a
  // handle counts.
  X_STATUS RetainHandle(X_HANDLE handle, uint32_t count = 1);
  X_STATUS ReleaseHandle(X_HANDLE handle);
  X_STATUS ReleaseHandleInLock(X_HANDLE handle);
  X_STATUS RemoveHandle(X_HANDLE handle);

  bool Save(ByteStream* stream);
  bool Restore(ByteStream* stream);
  // Borrow each unique object without a temporary vector, refcount churn or
  // table lock. All table producers must be quiescent for the entire visit.
  bool VisitQuiescent(bool (*visit)(XObject*, void*), void* context) const;

  // Restores a XObject reference with a handle. Mainly for internal use - do
  // not use.
  X_STATUS RestoreHandle(X_HANDLE handle, XObject* object);
  template <typename T>
  object_ref<T> LookupObject(X_HANDLE handle, bool already_locked = false) {
    auto object = LookupObject(handle, already_locked);
    if (object) {
      if (object->type() != T::kObjectType) {
        object->Release();
        return object_ref<T>();
      }
    }
    auto result = object_ref<T>(reinterpret_cast<T*>(object));
    return result;
  }

  // The host object that stands for the one a title made at |guest_ptr|, even
  // when its header does not say so any more, or null.
  object_ref<XObject> LookupNative(uint32_t guest_ptr);
  // Whether the handle in the table is all that keeps |object|, which the
  // caller has one reference to. Under the global critical region.
  bool IsOnlyInTable(XObject* object);
  // |object|, a host object, now stands for the one at |guest_ptr|.
  void SetNative(uint32_t guest_ptr, XObject* object);

  X_STATUS AddNameMapping(const std::string_view name, X_HANDLE handle);
  void RemoveNameMapping(const std::string_view name);
  X_STATUS GetObjectByName(const std::string_view name, X_HANDLE* out_handle);
  template <typename T>
  std::vector<object_ref<T>> GetObjectsByType(XObject::Type type) {
    std::vector<object_ref<T>> results;
    GetObjectsByType(
        type, reinterpret_cast<std::vector<object_ref<XObject>>*>(&results));
    return results;
  }

  template <typename T>
  std::vector<object_ref<T>> GetObjectsByType() {
    std::vector<object_ref<T>> results;
    GetObjectsByType(
        T::kObjectType,
        reinterpret_cast<std::vector<object_ref<XObject>>*>(&results));
    return results;
  }

 private:
  // The slot a handle names, in either table, or null for a handle
  // outside them.
  xe_handle_slot* LookupTableInLock(X_HANDLE handle);
  XObject* LookupObject(X_HANDLE handle, bool already_locked);
  void GetObjectsByType(XObject::Type type,
                        std::vector<object_ref<XObject>>* results);

  X_HANDLE TranslateHandle(X_HANDLE handle);
  static constexpr uint32_t GetHandleSlot(X_HANDLE handle, bool host) {
    handle &= host ? ~XObject::kHandleHostBase : ~XObject::kHandleBase;
    return handle >> 2;
  }

  xe::global_critical_region global_critical_region_;
  // Slots, free-slot search and growth are libretro/core_handle_table.h.
  // Host handles never use slot 0: is_handle_host_object does not take the
  // bare host base for one.
  xe_handle_table table_;
  xe_handle_table host_table_;
  xe_native_objects native_objects_ = {};
  std::unordered_map<string_key_case, X_HANDLE> name_table_;
};

// Generic lookup
template <>
object_ref<XObject> ObjectTable::LookupObject<XObject>(X_HANDLE handle,
                                                       bool already_locked);

}  // namespace util
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_UTIL_OBJECT_TABLE_H_
