/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/entry.h"

#include <utility>

#include "xenia/base/filesystem.h"
#include "xenia/base/string.h"
#include "xenia/vfs/device.h"
#include "xenia/vfs/file.h"

#include "libretro/core_guest_path.h"

namespace xe {
namespace vfs {

Entry::Entry(Device* device, Entry* parent, const std::string_view path)
    : device_(device),
      parent_(parent),
      attributes_(0),
      size_(0),
      allocation_size_(0),
      create_timestamp_(0),
      access_timestamp_(0),
      write_timestamp_(0),
      delete_on_close_(false) {
  assert_not_null(device);
  SetPath(path);
}

void Entry::SetPath(const std::string_view path) {
  // One block, written once. |path| may be part of the text it replaces.
  const std::string& mount_path = device_->mount_path();
  std::string absolute_path(
      xe_vfs_names_capacity(mount_path.size(), path.size()), '\0');
  absolute_path.resize(xe_vfs_names_build(
      absolute_path.data(), mount_path.data(), mount_path.size(), path.data(),
      path.size(), &names_));
  absolute_path_ = std::move(absolute_path);
  by_name_.node.name = name().data();
  by_name_.node.length = name().size();
}

void Entry::SetRootName(const std::string_view name) {
  absolute_path_ = name;
  names_.path_offset = 0;
  names_.name_offset = 0;
  names_.name_length = absolute_path_.size();
}

Entry::~Entry() { xe_name_index_free(&children_by_name_); }

Entry* Entry::AddChild(std::unique_ptr<Entry> child) {
  Entry* const added = child.get();
  children_.push_back(std::move(child));
  added->by_name_.entry = added;
  xe_name_index_add(&children_by_name_, &added->by_name_.node);
  return added;
}

std::unique_ptr<Entry> Entry::TakeChild(Entry* child) {
  auto it = std::ranges::find_if(
      children_, [child](const auto& entry) { return entry.get() == child; });
  if (it == children_.end()) {
    return nullptr;
  }
  std::unique_ptr<Entry> taken = std::move(*it);
  children_.erase(it);
  xe_name_index_remove(&children_by_name_, &child->by_name_.node);
  return taken;
}

void Entry::Dump(xe::StringBuffer* string_buffer, int indent) {
  for (int i = 0; i < indent; ++i) {
    string_buffer->Append(' ');
  }
  string_buffer->Append(name());
  string_buffer->Append('\n');
  for (auto& child : children_) {
    child->Dump(string_buffer, indent + 2);
  }
}

bool Entry::is_read_only() const { return device_->is_read_only(); }

Entry* Entry::GetChild(const std::string_view name) {
  auto global_lock = global_critical_region_.Acquire();
  xe_name_node* const node =
      xe_name_index_find(&children_by_name_, name.data(), name.size());
  return node ? reinterpret_cast<NameNode*>(node)->entry : nullptr;
}

Entry* Entry::ResolvePath(const std::string_view path) {
  // Walk the path, one separator at a time.
  Entry* entry = this;
  size_t cursor = 0, length;
  while (const char* part =
             xe_guest_path_next(path.data(), path.size(), &cursor, &length)) {
    entry = entry->GetChild(std::string_view(part, length));
    if (!entry) {
      // Not found.
      return nullptr;
    }
  }
  return entry;
}

Entry* Entry::IterateChildren(const xe::filesystem::WildcardEngine& engine,
                              size_t* current_index) {
  auto global_lock = global_critical_region_.Acquire();
  while (*current_index < children_.size()) {
    auto& child = children_[*current_index];
    *current_index = *current_index + 1;
    if (engine.Match(child->name())) {
      return child.get();
    }
  }
  return nullptr;
}

Entry* Entry::CreateEntry(const std::string_view name, uint32_t attributes) {
  auto global_lock = global_critical_region_.Acquire();
  if (is_read_only()) {
    return nullptr;
  }
  if (GetChild(name)) {
    // Already exists.
    return nullptr;
  }
  auto entry = CreateEntryInternal(name, attributes);
  if (!entry) {
    return nullptr;
  }
  Entry* const added = AddChild(std::move(entry));
  // TODO(benvanik): resort? would break iteration?
  Touch();
  return added;
}

File::File(uint32_t file_access, Entry* entry)
    : file_access_(file_access), entry_(entry) {
  if (entry_) {
    auto global_lock = xe::global_critical_region::AcquireDirect();
    ++entry_->open_files_;
    ++entry_->device_->open_files_;
  }
}

File::~File() {
  if (entry_) {
    auto global_lock = xe::global_critical_region::AcquireDirect();
    --entry_->open_files_;
    --entry_->device_->open_files_;
  }
}

EntryHold::EntryHold(Entry* entry) : entry_(entry) {
  if (entry_) {
    auto global_lock = xe::global_critical_region::AcquireDirect();
    ++entry_->open_files_;
    ++entry_->device_->open_files_;
  }
}

Entry* EntryHold::Release() {
  Entry* const entry = entry_;
  entry_ = nullptr;
  --entry->open_files_;
  --entry->device_->open_files_;
  return entry;
}

EntryHold::~EntryHold() {
  if (entry_) {
    auto global_lock = xe::global_critical_region::AcquireDirect();
    // A file that was to go once it is closed may have been, meanwhile.
    Release()->FilesClosed();
  }
}

bool EntryHold::Forget() {
  auto global_lock = xe::global_critical_region::AcquireDirect();
  Entry* const entry = Release();
  if (entry->parent() && entry->Delete()) {
    return true;
  }
  entry->FilesClosed();
  return false;
}

bool Entry::HasOpenFiles() const {
  auto global_lock = xe::global_critical_region::AcquireDirect();
  if (open_files_) {
    return true;
  }
  for (const auto& child : children_) {
    if (child->HasOpenFiles()) {
      return true;
    }
  }
  return false;
}

void Entry::FilesClosed() {
  auto global_lock = global_critical_region_.Acquire();
  if (open_files_) {
    return;
  }
  if (delete_on_close_ && parent_) {
    Delete();
  } else {
    Closed();
  }
}

bool Entry::Delete(Entry* entry) {
  auto global_lock = global_critical_region_.Acquire();
  if (is_read_only()) {
    return false;
  }
  if (entry->parent() != this) {
    return false;
  }
  // The files open on it would be left with none.
  if (entry->HasOpenFiles()) {
    return false;
  }
  if (!DeleteEntryInternal(entry)) {
    return false;
  }
  TakeChild(entry);
  Touch();
  return true;
}

bool Entry::Delete() {
  assert_not_null(parent_);
  return parent_->Delete(this);
}

void Entry::Touch() {
  // TODO(benvanik): update timestamps.
}

bool Entry::Rename(Entry* parent, const std::string_view name) {
  auto global_lock = global_critical_region_.Acquire();
  if (!parent_ || parent->device_ != device_ ||
      !RenameEntryInternal(parent, name)) {
    return false;
  }
  // In one directory it keeps its place in the order, but not in the index.
  if (parent != parent_) {
    std::unique_ptr<Entry> self = parent_->TakeChild(this);
    parent_ = parent;
    SetPath(ChildPath(parent, name));
    parent->AddChild(std::move(self));
  } else {
    xe_name_index_remove(&parent->children_by_name_, &by_name_.node);
    SetPath(ChildPath(parent, name));
    xe_name_index_add(&parent->children_by_name_, &by_name_.node);
  }
  for (auto& child : children_) {
    child->ParentMoved();
  }
  return true;
}

std::unique_ptr<Entry> Entry::Detach(Entry* child) {
  auto global_lock = global_critical_region_.Acquire();
  if (is_read_only() || child->parent_ != this || child->HasOpenFiles()) {
    return nullptr;
  }
  return TakeChild(child);
}

void Entry::Attach(std::unique_ptr<Entry> child) {
  auto global_lock = global_critical_region_.Acquire();
  AddChild(std::move(child));
}

void Entry::ParentMoved() {
  // The name lies in the text it is replaced with.
  const std::string own_name(name());
  SetPath(ChildPath(parent_, own_name));
  for (auto& child : children_) {
    child->ParentMoved();
  }
}

}  // namespace vfs
}  // namespace xe
