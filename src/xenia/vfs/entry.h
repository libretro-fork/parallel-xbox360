/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_ENTRY_H_
#define XENIA_VFS_ENTRY_H_

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "xenia/base/filesystem.h"
#include "xenia/base/filesystem_wildcard.h"
#include "xenia/base/mapped_memory.h"
#include "xenia/base/mutex.h"
#include "xenia/base/string_buffer.h"
#include "xenia/xbox.h"

#include "libretro/core_name_index.h"
#include "libretro/core_vfs_names.h"

namespace xe {
namespace kernel {
class KernelState;
class XFile;
}  // namespace kernel
}  // namespace xe

namespace xe {
namespace vfs {

class Device;
class File;

// Matches https://source.winehq.org/source/include/winternl.h#1591.
enum class FileAction {
  kSuperseded = 0,
  kOpened = 1,
  kCreated = 2,
  kOverwritten = 3,
  kExists = 4,
  kDoesNotExist = 5,
};

enum class FileDisposition {
  // If exist replace, else create.
  kSuperscede = 0,
  // If exist open, else error.
  kOpen = 1,
  // If exist error, else create.
  kCreate = 2,
  // If exist open, else create.
  kOpenIf = 3,
  // If exist open and overwrite, else error.
  kOverwrite = 4,
  // If exist open and overwrite, else create.
  kOverwriteIf = 5,
};

// Reuse xe::filesystem definition.
using FileAccess = xe::filesystem::FileAccess;

enum FileAttributeFlags : uint32_t {
  kFileAttributeNone = 0x0000,
  kFileAttributeReadOnly = 0x0001,
  kFileAttributeHidden = 0x0002,
  kFileAttributeSystem = 0x0004,
  kFileAttributeDirectory = 0x0010,
  kFileAttributeArchive = 0x0020,
  kFileAttributeDevice = 0x0040,
  kFileAttributeNormal = 0x0080,
  kFileAttributeTemporary = 0x0100,
  kFileAttributeCompressed = 0x0800,
  kFileAttributeEncrypted = 0x4000,
};

class Entry {
 public:
  virtual ~Entry();

  void Dump(xe::StringBuffer* string_buffer, int indent);

  Device* device() const { return device_; }
  Entry* parent() const { return parent_; }
  // The path on the device and the name are parts of the absolute path, read
  // where they lie (core_vfs_names.h): views that last as long as the entry
  // is not renamed.
  std::string_view path() const {
    return std::string_view(absolute_path_).substr(names_.path_offset);
  }
  const std::string& absolute_path() const { return absolute_path_; }
  std::string_view name() const {
    return std::string_view(absolute_path_)
        .substr(names_.name_offset, names_.name_length);
  }
  uint32_t attributes() const { return attributes_; }
  size_t size() const { return size_; }
  size_t allocation_size() const { return allocation_size_; }
  uint64_t create_timestamp() const { return create_timestamp_; }
  uint64_t access_timestamp() const { return access_timestamp_; }
  uint64_t write_timestamp() const { return write_timestamp_; }
  bool delete_on_close() const { return delete_on_close_; }

  // Files open on this entry, and whether there are on it or below it.
  uint32_t open_files() const { return open_files_; }
  bool HasOpenFiles() const;
  // Whether the host has it no more. Another program may have taken it.
  virtual bool IsGone() const { return false; }
  // Empties a file where it is. False when it has to be deleted and made
  // again.
  virtual bool Overwrite() { return false; }
  virtual bool IsEmptyFolder() const { return children_.empty(); }
  // Takes a file nobody has open out of this directory, and nothing from the
  // host, for one that replaces it; back in if that fails.
  std::unique_ptr<Entry> Detach(Entry* child);
  void Attach(std::unique_ptr<Entry> child);
  // The last file open on this one is closed: goes if it is to be deleted.
  void FilesClosed();

  void SetForDeletion(bool delete_on_close) {
    delete_on_close_ = delete_on_close;
  }

  bool is_read_only() const;

  Entry* GetChild(const std::string_view name);
  Entry* ResolvePath(const std::string_view path);

  const std::vector<std::unique_ptr<Entry>>& children() const {
    return children_;
  }
  size_t child_count() const { return children_.size(); }
  Entry* IterateChildren(const xe::filesystem::WildcardEngine& engine,
                         size_t* current_index);

  Entry* CreateEntry(const std::string_view name, uint32_t attributes);
  bool Delete(Entry* entry);
  bool Delete();
  void Touch();

  // Moves the entry into |parent|, a directory of the same device, as |name|.
  // False when the device does not, and nothing has changed.
  bool Rename(Entry* parent, const std::string_view name);
  // If successful, out_file points to a new file. When finished, call
  // file->Destroy()
  virtual X_STATUS Open(uint32_t desired_access, File** out_file) = 0;

  virtual bool can_map() const { return false; }
  virtual std::unique_ptr<MappedMemory> OpenMapped(MappedMemory::Mode mode,
                                                   size_t offset = 0,
                                                   size_t length = 0) {
    return nullptr;
  }
  virtual void update() { return; }

 protected:
  Entry(Device* device, Entry* parent, const std::string_view path);

  virtual std::unique_ptr<Entry> CreateEntryInternal(
      const std::string_view name, uint32_t attributes) {
    return nullptr;
  }
  virtual bool DeleteEntryInternal(Entry* entry) = 0;
  virtual bool RenameEntryInternal(Entry* parent, const std::string_view name) {
    return false;
  }
  // Nothing is open on the entry any more.
  virtual void Closed() {}
  // The directory above has another path than this entry was made with.
  virtual void ParentMoved();

  xe::global_critical_region global_critical_region_;
  Device* device_;
  Entry* parent_;
  // Names the entry from its path on the device.
  void SetPath(const std::string_view path);
  // For a device whose root goes by one text as its path, absolute path and
  // name.
  void SetRootName(const std::string_view name);

  std::string absolute_path_;
  xe_vfs_names names_;
  uint32_t attributes_;  // FileAttributeFlags
  size_t size_;
  size_t allocation_size_;
  uint64_t create_timestamp_;
  uint64_t access_timestamp_;
  uint64_t write_timestamp_;
  bool delete_on_close_;
  // The last of this one's children from now on. Returns it.
  Entry* AddChild(std::unique_ptr<Entry> child);

 private:
  // Out of this one's children, or null if it is none of them.
  std::unique_ptr<Entry> TakeChild(Entry* child);
  std::vector<std::unique_ptr<Entry>> children_;
  // The same by name, each by its own node.
  xe_name_index children_by_name_ = {};
  struct NameNode {
    xe_name_node node;
    Entry* entry;
  } by_name_ = {};

  friend class File;
  friend class EntryHold;
  uint32_t open_files_ = 0;  // under the global critical region
};

// Keeps an entry, and the device it is on, while it is used outside of the
// global critical region, as an open file does: it is not deleted until then.
// Taken within the region the entry was looked up in.
class EntryHold {
 public:
  EntryHold() = default;
  explicit EntryHold(Entry* entry);
  EntryHold(EntryHold&& other) noexcept : entry_(other.entry_) {
    other.entry_ = nullptr;
  }
  EntryHold& operator=(EntryHold&& other) noexcept {
    std::swap(entry_, other.entry_);
    return *this;
  }
  ~EntryHold();

  explicit operator bool() const { return entry_ != nullptr; }
  Entry* operator->() const { return entry_; }
  Entry* get() const { return entry_; }
  // Lets go of it and has its directory forget it, if nobody else has it.
  bool Forget();

 private:
  Entry* Release();
  Entry* entry_ = nullptr;
};

// The path on the device of a child of |parent| called |name|, for making its
// entry: built on the stack when it fits, which any path a title can name
// does, and not kept.
class ChildPath {
 public:
  ChildPath(const Entry* parent, const std::string_view name) {
    const std::string_view parent_path = parent->path();
    const size_t capacity =
        xe_vfs_names_capacity(parent_path.size(), name.size());
    char* out = stack_;
    if (capacity > sizeof(stack_)) {
      heap_.resize(capacity);
      out = heap_.data();
    }
    xe_vfs_names ignored;
    size_ = xe_vfs_names_build(out, parent_path.data(), parent_path.size(),
                               name.data(), name.size(), &ignored);
    data_ = out;
  }
  ChildPath(const ChildPath&) = delete;
  ChildPath& operator=(const ChildPath&) = delete;

  operator std::string_view() const { return std::string_view(data_, size_); }

 private:
  char stack_[512];
  std::string heap_;
  const char* data_;
  size_t size_;
};

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_ENTRY_H_
