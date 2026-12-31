/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/virtual_file_system.h"

#include "libretro/core_utf8.h"
#include "libretro/core_content_extract.h"
#include "xenia/vfs/content_input.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/kernel/xfile.h"

#include "libretro/core_guest_path.h"

namespace xe {
namespace vfs {

VirtualFileSystem::VirtualFileSystem() {}

VirtualFileSystem::~VirtualFileSystem() {
  // Delete all devices.
  // This will explode if anyone is still using data from them.
  Clear();
}

void VirtualFileSystem::Clear() {
  devices_.clear();
  retired_devices_.clear();
  xe_path_links_free(&symlinks_);
}

bool VirtualFileSystem::RegisterDevice(std::unique_ptr<Device> device) {
  auto global_lock = global_critical_region_.Acquire();
  FreeRetiredDevices();
  devices_.emplace_back(std::move(device));
  return true;
}

void VirtualFileSystem::FreeRetiredDevices() {
  std::erase_if(retired_devices_, [](const std::unique_ptr<Device>& device) {
    return !device->open_files();
  });
}

bool VirtualFileSystem::UnregisterDevice(const std::string_view path) {
  auto global_lock = global_critical_region_.Acquire();
  for (auto it = devices_.begin(); it != devices_.end(); ++it) {
    if ((*it)->mount_path() == path) {
      XELOGD("Unregistered device: {}", (*it)->mount_path());
      if ((*it)->open_files()) {
        retired_devices_.push_back(std::move(*it));
      }
      devices_.erase(it);
      FreeRetiredDevices();
      return true;
    }
  }
  return false;
}

Device* VirtualFileSystem::GetDevice(const std::string_view path) {
  auto global_lock = global_critical_region_.Acquire();
  for (auto it = devices_.begin(); it != devices_.end(); ++it) {
    if ((*it)->mount_path() == path) {
      return (*it).get();
    }
  }
  return nullptr;
}

bool VirtualFileSystem::RegisterSymbolicLink(const std::string_view path,
                                             const std::string_view target) {
  auto global_lock = global_critical_region_.Acquire();
  if (!xe_path_links_add(&symlinks_, path.data(), path.size(), target.data(),
                         target.size())) {
    XELOGE("Trying to re-register already registered symbolic link: {} => {}",
           path, target);
    return false;
  }
  XELOGD("Registered symbolic link: {} => {}", path, target);
  return true;
}

bool VirtualFileSystem::UnregisterSymbolicLink(const std::string_view path) {
  auto global_lock = global_critical_region_.Acquire();
  return xe_path_links_remove(&symlinks_, path.data(), path.size());
}

bool VirtualFileSystem::IsSymbolicLinkRegistered(const std::string_view path) {
  auto global_lock = global_critical_region_.Acquire();
  return xe_path_links_find(symlinks_, path.data(), path.size()) != nullptr;
}

bool VirtualFileSystem::FindSymbolicLink(const std::string_view path,
                                         std::string& target) {
  auto global_lock = global_critical_region_.Acquire();
  const xe_path_link* const link =
      xe_path_links_match(symlinks_, path.data(), path.size());
  if (!link) {
    return false;
  }
  target.assign(xe_path_link_target(link), link->target_length);
  return true;
}

namespace {

// A mount path matches only on a whole path component. Without this a device
// mounted at ...\Content also swallows ...\Content_Eng.
bool MountPathMatches(const std::string_view path,
                      const std::string_view mount_path) {
  if (mount_path.empty()) {
    return false;
  }
  const char last = mount_path.back();
  // Links name a \Device\Content\N\ root without the trailing separator.
  if (last == '\\' && path.size() + 1 == mount_path.size()) {
    return xe::utf8::equal_case(path, mount_path.substr(0, path.size()));
  }
  if (!xe::utf8::starts_with_case(path, mount_path)) {
    return false;
  }
  // Mounts ending in a delimiter already sit on a component boundary.
  if (last == '\\' || last == ':') {
    return true;
  }
  return path.size() == mount_path.size() || path[mount_path.size()] == '\\';
}

}  // namespace

Entry* VirtualFileSystem::ResolvePath(const std::string_view path) {
  auto global_lock = global_critical_region_.Acquire();

  // Resolve relative paths. One that has nothing to resolve, as most have,
  // is read where it is.
  std::string canonical_path;
  std::string_view normalized_path = path;
  if (!xe_guest_path_is_canonical(path.data(), path.size())) {
    canonical_path = xe::utf8::canonicalize_guest_path(path);
    normalized_path = canonical_path;
  }

  // Resolve symlinks.
  char resolved_path[1024];
  size_t resolved_length;
  switch (xe_path_links_resolve(symlinks_, normalized_path.data(),
                                normalized_path.size(), resolved_path,
                                sizeof(resolved_path), &resolved_length)) {
    case XE_PATH_LINKS_NONE:
      break;
    case XE_PATH_LINKS_RESOLVED:
      normalized_path = std::string_view(resolved_path, resolved_length);
      break;
    default:
      XELOGE("Symbolic links of {} never end or lead too far", path);
      break;
  }

  // Find the device with the longest matching mount path. Devices nest, e.g.
  // \Device\Harddisk0\Partition1\Content lives inside \Device\Harddisk0, so the
  // most specific mount must win regardless of registration order.
  Device* device = nullptr;
  for (const auto& d : devices_) {
    if (MountPathMatches(normalized_path, d->mount_path()) &&
        (!device || d->mount_path().size() > device->mount_path().size())) {
      device = d.get();
    }
  }
  if (!device) {
    // Supress logging the error for ShaderDumpxe:\CompareBackEnds as this is
    // not an actual problem nor something we care about.
    if (path != "ShaderDumpxe:\\CompareBackEnds") {
      XELOGE("ResolvePath({}) failed - device not found", path);
    }
    return nullptr;
  }

  auto relative_path = normalized_path.substr(
      std::min(normalized_path.size(), device->mount_path().size()));
  return device->ResolvePath(relative_path);
}

Entry* VirtualFileSystem::CreatePath(const std::string_view path,
                                     uint32_t attributes) {
  auto global_lock = global_critical_region_.Acquire();

  // The longest part of the path that is there. A device's mount spans several
  // components.
  size_t known = path.size();
  Entry* entry = nullptr;
  for (;;) {
    while (known && (path[known - 1] == '\\' || path[known - 1] == '/')) {
      --known;
    }
    if (!known) {
      return nullptr;
    }
    entry = ResolvePath(path.substr(0, known));
    if (entry) {
      break;
    }
    while (known && path[known - 1] != '\\' && path[known - 1] != '/') {
      --known;
    }
  }

  // The rest is made.
  size_t length;
  const char* name =
      xe_guest_path_next(path.data(), path.size(), &known, &length);
  while (name && entry) {
    size_t next_length;
    const char* const next =
        xe_guest_path_next(path.data(), path.size(), &known, &next_length);
    entry = entry->CreateEntry(std::string_view(name, length),
                               next ? kFileAttributeDirectory : attributes);
    name = next;
    length = next_length;
  }
  return entry;
}

X_STATUS VirtualFileSystem::FindOrCreate(
    Entry* root_entry, const std::string_view path,
    FileDisposition creation_disposition, bool wants_write, bool is_directory,
    bool is_non_directory, EntryHold* out_entry, FileAction* out_action) {
  auto global_lock = global_critical_region_.Acquire();

  // TODO(gibbed): should 'is_directory' remain as a bool or should it be
  // flipped to a generic FileAttributeFlags?

  // Lookup host device/parent path.
  // If no device or parent, fail.
  Entry* parent_entry = nullptr;
  Entry* entry = nullptr;

  // The directory and the name are parts of |path|, read where they lie.
  const std::string_view base_path = path.substr(
      0, xe_utf8_path_base(path.data(), path.size(), '\\'));
  if (!base_path.empty()) {
    parent_entry = !root_entry ? ResolvePath(base_path)
                               : root_entry->ResolvePath(base_path);
    if (!parent_entry) {
      *out_action = FileAction::kDoesNotExist;
      return X_STATUS_OBJECT_PATH_NOT_FOUND;
    }

    size_t name_length;
    const size_t name_offset =
        xe_utf8_path_name(path.data(), path.size(), '\\', &name_length);
    entry = parent_entry->GetChild(path.substr(name_offset, name_length));
  } else if (path.empty() && root_entry) {
    // An empty relative path is the root entry itself. Replacing it would
    // delete what the root handle still refers to.
    if (creation_disposition == FileDisposition::kSuperscede ||
        creation_disposition == FileDisposition::kOverwrite ||
        creation_disposition == FileDisposition::kOverwriteIf) {
      *out_action = FileAction::kDoesNotExist;
      return X_STATUS_ACCESS_DENIED;
    }
    entry = root_entry;
  } else {
    entry = !root_entry ? ResolvePath(path) : root_entry->GetChild(path);
  }

  if (entry) {
    if (entry->attributes() & kFileAttributeDirectory && is_non_directory) {
      return X_STATUS_FILE_IS_A_DIRECTORY;
    }

    // One the host has no more is in nobody's way.
    if (creation_disposition == FileDisposition::kCreate && entry->parent() &&
        entry->IsGone() && entry->Delete()) {
      entry = nullptr;
    }
  }

  // Check if exists (if we need it to), or that it doesn't (if it shouldn't).
  switch (creation_disposition) {
    case FileDisposition::kOpen:
    case FileDisposition::kOverwrite:
      // Must exist.
      if (!entry) {
        *out_action = FileAction::kDoesNotExist;
        return X_STATUS_OBJECT_NAME_NOT_FOUND;
      }
      break;
    case FileDisposition::kCreate:
      // Must not exist.
      if (entry) {
        *out_action = FileAction::kExists;
        return X_STATUS_OBJECT_NAME_COLLISION;
      }
      break;
    default:
      // Either way, ok.
      break;
  }

  // Verify permissions.
  if (wants_write && ((parent_entry && parent_entry->is_read_only()) ||
                      (entry && entry->is_read_only()))) {
    // Fail if read only device and wants write.
    // return X_STATUS_ACCESS_DENIED;
    // TODO(benvanik): figure out why games are opening read-only files with
    // write modes.
    XELOGW("Attempted to open read-only file/dir for write: {}", path);
  }

  if (!entry) {
    *out_action = FileAction::kCreated;
  } else {
    // May need to delete, if it exists.
    switch (creation_disposition) {
      case FileDisposition::kCreate:
        // Shouldn't be possible to hit this.
        assert_always();
        return X_STATUS_ACCESS_DENIED;
      case FileDisposition::kSuperscede:
        // Replace (by delete + recreate).
        if (!entry->Delete()) {
          return X_STATUS_ACCESS_DENIED;
        }
        entry = nullptr;
        *out_action = FileAction::kSuperseded;
        break;
      case FileDisposition::kOpen:
      case FileDisposition::kOpenIf:
        // Normal open.
        *out_action = FileAction::kOpened;
        break;
      case FileDisposition::kOverwrite:
      case FileDisposition::kOverwriteIf:
        // Overwrite, where it cannot be done in place by delete + recreate.
        if (!entry->Overwrite()) {
          if (!entry->Delete()) {
            return X_STATUS_ACCESS_DENIED;
          }
          entry = nullptr;
        }
        *out_action = FileAction::kOverwritten;
        break;
    }
  }
  if (!entry) {
    // Create if needed (either new or as a replacement), in the directory it
    // was looked for in.
    const uint32_t attributes =
        !is_directory ? kFileAttributeNormal : kFileAttributeDirectory;
    size_t name_length;
    const size_t name_offset =
        xe_utf8_path_name(path.data(), path.size(), '\\', &name_length);
    Entry* const directory = parent_entry ? parent_entry : root_entry;
    entry = directory ? directory->CreateEntry(
                            path.substr(name_offset, name_length), attributes)
                      : CreatePath(path, attributes);
    if (!entry) {
      return X_STATUS_ACCESS_DENIED;
    }
  }

  *out_entry = EntryHold(entry);
  return X_STATUS_SUCCESS;
}

X_STATUS VirtualFileSystem::OpenFile(Entry* root_entry,
                                     const std::string_view path,
                                     FileDisposition creation_disposition,
                                     uint32_t desired_access, bool is_directory,
                                     bool is_non_directory, File** out_file,
                                     FileAction* out_action) {
  // Cleanup access.
  if (desired_access & FileAccess::kGenericRead) {
    desired_access |= FileAccess::kFileReadData;
  }
  if (desired_access & FileAccess::kGenericWrite) {
    desired_access |= FileAccess::kFileWriteData;
  }
  if (desired_access & FileAccess::kGenericAll) {
    desired_access |= FileAccess::kFileReadData | FileAccess::kFileWriteData;
  }

  const bool wants_write = desired_access & FileAccess::kFileWriteData ||
                           desired_access & FileAccess::kFileAppendData;

  for (bool again = false;; again = true) {
    EntryHold entry;
    X_STATUS result =
        FindOrCreate(root_entry, path, creation_disposition, wants_write,
                     is_directory, is_non_directory, &entry, out_action);
    if (XFAILED(result)) {
      return result;
    }
    if (wants_write && entry->is_read_only()) {
      desired_access = FileAccess::kGenericRead | FileAccess::kFileReadData;
    }
    // The host can take its time, so this is outside of the global critical
    // region.
    result = entry->Open(desired_access, out_file);
    if (XSUCCEEDED(result)) {
      return result;
    }
    *out_action = FileAction::kDoesNotExist;
    // The host may have it no more. Then neither is it here, and it is looked
    // for again, for it may have to be made.
    if (again || !entry->IsGone() || !entry.Forget()) {
      return result;
    }
  }
}

X_STATUS VirtualFileSystem::RenameEntry(Entry* entry, Entry* root_entry,
                                        const std::string_view path,
                                        bool replace_existing) {
  auto global_lock = global_critical_region_.Acquire();

  std::string canonical_path;
  std::string_view target = path;
  if (!xe_guest_path_is_canonical(path.data(), path.size())) {
    canonical_path = xe::utf8::canonicalize_guest_path(path);
    target = canonical_path;
  }
  const std::string_view base =
      target.substr(0, xe_utf8_path_base(target.data(), target.size(), '\\'));
  size_t name_length;
  const size_t name_offset =
      xe_utf8_path_name(target.data(), target.size(), '\\', &name_length);
  const std::string_view name = target.substr(name_offset, name_length);
  if (!xe_guest_path_is_name(name.data(), name.size())) {
    return X_STATUS_OBJECT_NAME_INVALID;
  }

  Entry* parent = root_entry ? root_entry : entry->parent();
  if (!base.empty()) {
    parent = root_entry ? root_entry->ResolvePath(base) : ResolvePath(base);
  }
  if (!parent || !(parent->attributes() & kFileAttributeDirectory)) {
    return X_STATUS_OBJECT_PATH_NOT_FOUND;
  }
  if (parent->device() != entry->device()) {
    return X_STATUS_NOT_SAME_DEVICE;
  }
  if (!entry->parent() || entry->is_read_only()) {
    return X_STATUS_ACCESS_DENIED;
  }
  // A directory cannot go into itself.
  for (Entry* above = parent; above; above = above->parent()) {
    if (above == entry) {
      return X_STATUS_INVALID_PARAMETER;
    }
  }
  Entry* existing = parent->GetChild(name);
  std::unique_ptr<Entry> replaced;
  if (existing && existing != entry) {
    if (!replace_existing) {
      return X_STATUS_OBJECT_NAME_COLLISION;
    }
    if (existing->attributes() & kFileAttributeDirectory) {
      return X_STATUS_ACCESS_DENIED;
    }
    if (existing->name() == name) {
      // The host puts the one in the place of the other in one step.
      replaced = parent->Detach(existing);
      if (!replaced) {
        return X_STATUS_ACCESS_DENIED;
      }
    } else if (!existing->Delete()) {
      // In another case, which is another file to some hosts.
      return X_STATUS_ACCESS_DENIED;
    }
  }
  if (entry->Rename(parent, name)) {
    return X_STATUS_SUCCESS;
  }
  if (replaced) {
    parent->Attach(std::move(replaced));
  }
  return X_STATUS_ACCESS_DENIED;
}

bool VirtualFileSystem::ReplaceFile(const std::string_view path,
                                    std::span<const uint8_t> data) {
  const std::string new_path = std::string(path) + ".new";
  File* file = nullptr;
  FileAction action;
  if (OpenFile(nullptr, new_path, FileDisposition::kOverwriteIf,
               FileAccess::kGenericWrite, false, true, &file,
               &action) != X_STATUS_SUCCESS) {
    return false;
  }
  size_t written = 0;
  const X_STATUS status = file->WriteSync(data, 0, &written);
  file->Destroy();
  auto global_lock = global_critical_region_.Acquire();
  Entry* entry = ResolvePath(new_path);
  if (!entry) {
    return false;
  }
  if (status == X_STATUS_SUCCESS && written == data.size() &&
      RenameEntry(entry, nullptr, path, true) == X_STATUS_SUCCESS) {
    return true;
  }
  XELOGE("Cannot replace {}: it stays as it was", path);
  entry->Delete();
  return false;
}

X_STATUS VirtualFileSystem::ExtractContentFile(Entry* entry,
                                               const xe::HostPath& base_path) {
  if (!entry || (entry->attributes() & kFileAttributeDirectory))
    return X_STATUS_INVALID_PARAMETER;
  ContentInput input(entry);
#if XE_PLATFORM_WIN32
  const std::string& directory = base_path.str();
  const char* directory_view = directory.c_str();
#else
  const char* directory_view = base_path.c_str();
#endif
  return xe_content_extract_file(input.source(), directory_view,
      entry->name().data(), entry->name().size()) ?
      X_STATUS_SUCCESS : X_STATUS_UNSUCCESSFUL;
}
}  // namespace vfs
}  // namespace xe
