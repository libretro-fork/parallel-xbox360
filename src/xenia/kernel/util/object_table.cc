/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/util/object_table.h"

#include "xenia/base/byte_stream.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/xobject.h"
#include "xenia/kernel/xthread.h"

namespace xe {
namespace kernel {
namespace util {

ObjectTable::ObjectTable() {
  // A socket's handle is its slot alone, and handle 0 is none.
  xe_handle_table_init(&table_, 1);
  xe_handle_table_init(&host_table_, 1);
}

ObjectTable::~ObjectTable() { Reset(); }

void ObjectTable::Reset() {
  auto global_lock = global_critical_region_.Acquire();

  // Release all objects, clearing their handles first so destructors
  // don't assert on a handle list that is not empty.
  for (xe_handle_table* table : {&table_, &host_table_}) {
    for (uint32_t n = 0; n < xe_handle_table_capacity(table); n++) {
      xe_handle_slot* const slot = xe_handle_table_slot(table, n);
      auto object = static_cast<XObject*>(xe_handle_slot_object(slot));
      if (object) {
        object->handle_list()->count = 0;
        slot->ref_count = 0;
        object->Release();
      }
    }
    xe_handle_table_free(table);
  }
  xe_native_objects_free(&native_objects_);
  xe_object_names_free(&names_);
}

object_ref<XObject> ObjectTable::LookupNative(uint32_t guest_ptr) {
  auto global_lock = global_critical_region_.Acquire();
  auto object = object_ref<XObject>(
      LookupObject(xe_native_objects_find(&native_objects_, guest_ptr)));
  // The handle may be another object's by now.
  if (object &&
      (!object->is_host_object() || object->guest_object() != guest_ptr)) {
    object.reset();
  }
  return object;
}

bool ObjectTable::IsOnlyInTable(XObject* object) {
  const xe_handle_slot* slot =
      object->has_handle() ? LookupTableInLock(object->handle()) : nullptr;
  return slot && slot->ref_count == 1 && object->handle_list()->count == 1 &&
         object->pointer_references() == 2;
}

void ObjectTable::SetNative(uint32_t guest_ptr, XObject* object) {
  auto global_lock = global_critical_region_.Acquire();
  xe_native_objects_put(&native_objects_, guest_ptr, object->handle());
}

X_STATUS ObjectTable::AddHandle(XObject* object, X_HANDLE* out_handle,
                                bool force_guest_handle) {
  X_STATUS result = X_STATUS_SUCCESS;

  uint32_t handle = 0;
  {
    auto global_lock = global_critical_region_.Acquire();

    // Find a free slot.
    unsigned slot = 0;
    bool host_object = object->is_host_object() && !force_guest_handle;
    xe_handle_table* table = host_object ? &host_table_ : &table_;
    if (!xe_handle_table_find(table, &slot) ||
        !xe_handle_list_reserve(object->handle_list(),
                                object->handle_list()->count + 1)) {
      result = X_STATUS_NO_MEMORY;
    }

    // Stash.
    if (XSUCCEEDED(result)) {
      // Retain so long as the object is in the table.
      object->Retain();
      xe_handle_table_slot(table, slot)->ref_count = 1;
      xe_handle_table_set(table, slot, object);
      handle = slot << 2;
      if (!host_object) {
        if (object->type() != XObject::Type::Socket) {
          handle += XObject::kHandleBase;
        }
      } else {
        handle += XObject::kHandleHostBase;
      }
      xe_handle_list_add(object->handle_list(), handle);

      XELOGD("Added handle:{:08X} for {}", handle, typeid(*object).name());
    }
  }

  if (XSUCCEEDED(result)) {
    if (out_handle) {
      *out_handle = handle;
    }
  }

  return result;
}

X_STATUS ObjectTable::DuplicateHandle(X_HANDLE handle, X_HANDLE* out_handle) {
  X_STATUS result = X_STATUS_SUCCESS;
  handle = TranslateHandle(handle);

  XObject* object = LookupObject(handle);
  if (object) {
    // The duplicate goes to the guest even when the object is a host one.
    result = AddHandle(object, out_handle, true);
    object->Release();  // Release the ref that LookupObject took
  } else {
    result = X_STATUS_INVALID_HANDLE;
  }

  return result;
}

X_STATUS ObjectTable::RetainHandle(X_HANDLE handle, uint32_t count) {
  auto global_lock = global_critical_region_.Acquire();

  xe_handle_slot* entry = LookupTableInLock(handle);
  if (!entry) {
    return X_STATUS_INVALID_HANDLE;
  }

  // More references than the count holds are not taken.
  return xe_handle_slot_retain(entry, count) ? X_STATUS_SUCCESS
                                             : X_STATUS_UNSUCCESSFUL;
}

X_STATUS ObjectTable::ReleaseHandle(X_HANDLE handle) {
  XObject* removed = nullptr;
  {
    auto global_lock = global_critical_region_.Acquire();
    xe_handle_slot* entry = LookupTableInLock(handle);
    if (!entry) {
      return X_STATUS_INVALID_HANDLE;
    }
    // FIXME: Return a status code telling the caller it wasn't released
    // (but not a failure code)
    if (--entry->ref_count == 0) {
      // No more references. Remove it from the table.
      removed = TakeObjectInLock(TranslateHandle(handle));
    }
  }
  // What goes with the object can take long, as closing a file does.
  if (removed) {
    removed->Release();
  }
  return X_STATUS_SUCCESS;
}

X_STATUS ObjectTable::RemoveHandle(X_HANDLE handle) {
  handle = TranslateHandle(handle);
  if (!handle) {
    return X_STATUS_INVALID_HANDLE;
  }
  XObject* removed;
  {
    auto global_lock = global_critical_region_.Acquire();
    if (!LookupTableInLock(handle)) {
      return X_STATUS_INVALID_HANDLE;
    }
    removed = TakeObjectInLock(handle);
  }
  if (removed) {
    removed->Release();
  }
  return X_STATUS_SUCCESS;
}

XObject* ObjectTable::TakeObjectInLock(X_HANDLE handle) {
  xe_handle_slot* const entry = LookupTableInLock(handle);
  auto object =
      entry ? static_cast<XObject*>(xe_handle_slot_object(entry)) : nullptr;
  if (!object) {
    return nullptr;
  }
  const bool is_host_object = XObject::is_handle_host_object(handle);
  // Threads that are looking it up right now get a reference each.
  object->AddReferences(int(XE_HANDLE_LOOKUPS));
  const int lookups =
      xe_handle_table_take(is_host_object ? &host_table_ : &table_,
                           GetHandleSlot(handle, is_host_object));
  object->AddReferences(lookups - int(XE_HANDLE_LOOKUPS));
  assert_zero(entry->ref_count);
  entry->ref_count = 0;

  // Take this handle off the object's list.
  xe_handle_list_remove(object->handle_list(), handle);

  XELOGD("Removed handle:{:08X} for {}", handle, typeid(*object).name());

  // Its name is free again with the last handle that it was opened by.
  if (!object->name().empty()) {
    const xe_handle_list* left = object->handle_list();
    xe_object_names_close(&names_, object->name().data(), object->name().size(),
                          handle, left->count ? left->items[0] : 0);
  }
  return object;
}

xe_handle_slot* ObjectTable::LookupTableInLock(X_HANDLE handle) {
  handle = TranslateHandle(handle);
  if (!handle) {
    return nullptr;
  }

  // A slot one past the end used to pass here, and a retain or a close of
  // such a handle then counted in memory after the table.
  const bool is_host_object = XObject::is_handle_host_object(handle);
  return xe_handle_table_slot(is_host_object ? &host_table_ : &table_,
                              GetHandleSlot(handle, is_host_object));
}

// Generic lookup
template <>
object_ref<XObject> ObjectTable::LookupObject<XObject>(X_HANDLE handle) {
  return object_ref<XObject>(LookupObject(handle));
}

XObject* ObjectTable::LookupObject(X_HANDLE handle) {
  handle = TranslateHandle(handle);
  if (!handle) {
    return nullptr;
  }
  const bool is_host_object = XObject::is_handle_host_object(handle);
  xe_handle_slot* const slot =
      xe_handle_table_slot(is_host_object ? &host_table_ : &table_,
                           GetHandleSlot(handle, is_host_object));
  auto object =
      slot ? static_cast<XObject*>(xe_handle_slot_borrow(slot)) : nullptr;
  if (object) {
    object->Retain();
    if (!xe_handle_slot_return(slot, object)) {
      // Its handle was closed meanwhile, with a reference for this lookup.
      object->Release();
    }
  }
  return object;
}

void ObjectTable::GetObjectsByType(XObject::Type type,
                                   std::vector<object_ref<XObject>>* results) {
  auto global_lock = global_critical_region_.Acquire();
  for (const xe_handle_table* table : {&host_table_, &table_}) {
    for (uint32_t slot = 0; slot < xe_handle_table_capacity(table); ++slot) {
      auto object = static_cast<XObject*>(xe_handle_table_object(table, slot));
      if (object && object->type() == type) {
        object->Retain();
        results->push_back(object_ref<XObject>(object));
      }
    }
  }
}

X_HANDLE ObjectTable::TranslateHandle(X_HANDLE handle) {
  // chrispy: reordered these by likelihood, most likely case is that handle is
  // not a special handle
  XE_LIKELY_IF(handle < 0xFFFFFFFE) { return handle; }
  else if (handle == 0xFFFFFFFF) {
    return 0;
  }
  else {
    return XThread::GetCurrentThreadHandle();
  }
}

X_STATUS ObjectTable::AddNameMapping(const std::string_view name,
                                     X_HANDLE handle) {
  auto global_lock = global_critical_region_.Acquire();
  return xe_object_names_add(&names_, name.data(), name.size(), handle)
             ? X_STATUS_SUCCESS
             : X_STATUS_OBJECT_NAME_COLLISION;
}

X_STATUS ObjectTable::GetObjectByName(const std::string_view name,
                                      X_HANDLE* out_handle) {
  // Names are case-insensitive.
  auto global_lock = global_critical_region_.Acquire();
  const X_HANDLE handle =
      xe_object_names_find(&names_, name.data(), name.size());
  if (!handle) {
    *out_handle = X_INVALID_HANDLE_VALUE;
    return X_STATUS_OBJECT_NAME_NOT_FOUND;
  }
  *out_handle = handle;

  // We need to ref the handle. I think.
  auto obj = LookupObject(handle);
  if (obj) {
    obj->RetainHandle();
    obj->Release();
  }

  return X_STATUS_SUCCESS;
}

bool ObjectTable::Save(ByteStream* stream) {
  for (const xe_handle_table* table : {&host_table_, &table_}) {
    const uint32_t capacity = xe_handle_table_capacity(table);
    stream->Write<uint32_t>(capacity);
    for (uint32_t i = 0; i < capacity; i++) {
      stream->Write<int32_t>(xe_handle_table_slot(table, i)->ref_count);
    }
  }

  return true;
}

bool ObjectTable::VisitQuiescent(bool (*visit)(XObject*, void*),
                                 void* context) const {
  if (!visit) return false;
  for (unsigned host = 0; host < 2; ++host) {
    const xe_handle_table* table = host ? &host_table_ : &table_;
    for (uint32_t slot = 0; slot < xe_handle_table_capacity(table); ++slot) {
      auto object = static_cast<XObject*>(xe_handle_table_object(table, slot));
      if (!object || !object->has_handle()) continue;
      const X_HANDLE base =
          host ? XObject::kHandleHostBase
               : (object->type() == XObject::Type::Socket
                      ? 0
                      : XObject::kHandleBase);
      if (object->handle() != (base | (slot << 2))) continue;
      if (!visit(object, context)) return false;
    }
  }
  return true;
}

bool ObjectTable::Restore(ByteStream* stream) {
  // A table already larger than the saved one keeps its size: the slots
  // past the saved ones may hold objects, and the mark must stay inside.
  for (xe_handle_table* table : {&host_table_, &table_}) {
    const uint32_t count = stream->Read<uint32_t>();
    if (count > stream->remaining() / sizeof(int32_t) ||
        !xe_handle_table_grow(table, count)) {
      return false;
    }
    for (uint32_t i = 0; i < count; i++) {
      xe_handle_table_slot(table, i)->ref_count = stream->Read<int32_t>();
    }
  }

  return true;
}

X_STATUS ObjectTable::RestoreHandle(X_HANDLE handle, XObject* object) {
  const bool is_host_object = XObject::is_handle_host_object(handle);
  if (!object || (handle & 3) ||
      !xe_handle_table_set(is_host_object ? &host_table_ : &table_,
                           GetHandleSlot(handle, is_host_object), object)) {
    return X_STATUS_INVALID_HANDLE;
  }
  object->Retain();
  return X_STATUS_SUCCESS;
}

}  // namespace util
}  // namespace kernel
}  // namespace xe
