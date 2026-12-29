/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/patcher/patcher.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <system_error>
#include <utility>

#include "embedded_bundle_patches.h"
#include "libretro/core_decompress.h"
#include "libretro/core_patch_file.h"
#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"

DEFINE_bool(apply_patches, true, "Enables custom patching functionality",
            "General");

namespace xe {
namespace patcher {

std::vector<PatchFile> BundledPatchFiles(uint32_t title_id) {
  std::vector<PatchFile> files;
  const size_t kSize = embedded_bundle_patches::kBundleRawSize;
  uint8_t* raw = nullptr;
  size_t size = 0;
  if (!title_id ||
      !xe_decompress_alloc(&raw, &size, embedded_bundle_patches::kBundleData,
                           embedded_bundle_patches::kBundleSize, 15, kSize,
                           kSize)) {
    return files;
  }
  const std::unique_ptr<uint8_t, decltype(&std::free)> bundle(raw, &std::free);
  size_t at = 0;
  const char* name;
  const char* text;
  uint32_t name_size, text_size;
  while (xe_patch_bundle_next(raw, size, &at, &name, &name_size, &text,
                              &text_size)) {
    xe_patch_file head;
    if (xe_patch_file_open(&head, text, text_size) &&
        head.title_id == title_id && xe_patch_file_check(&head)) {
      files.push_back(
          {std::string(name, name_size), std::string(text, text_size), {}});
    }
  }
  std::ranges::sort(files, {}, &PatchFile::name);
  return files;
}

Patcher::Patcher(std::filesystem::path patches_dir)
    : patches_dir_(std::move(patches_dir)) {}

void Patcher::SetSelected(std::vector<PatchFile> files) {
  selected_ = std::move(files);
}

bool Patcher::ApplyPatchesForTitle(Memory* memory, uint32_t title_id,
                                   std::optional<uint64_t> hash) {
  if (!cvars::apply_patches || !hash) {
    return false;
  }
  bool writable_code = false;
  for (const PatchFile& file : selected_) {
    writable_code |=
        ApplyFile(memory, file.name, file.text, file.enabled, title_id, *hash);
  }
  std::error_code error;
  if (!std::filesystem::is_directory(patches_dir_, error)) {
    return writable_code;
  }
  for (const auto& entry : xe::filesystem::DirectoryList(patches_dir_)) {
    const std::string name(entry.name, entry.length);
    if (!xe_rule_patch_file_name(name.data(), name.size()) ||
        std::ranges::find(selected_, name, &PatchFile::name) !=
            selected_.end()) {
      continue;
    }
    writable_code |=
        ApplyFile(memory, name,
                  xe::filesystem::ReadAllText(patches_dir_ / xe::to_path(name)),
                  {}, title_id, *hash);
  }
  return writable_code;
}

bool Patcher::ApplyFile(Memory* memory, const std::string& name,
                        std::string_view text, const std::vector<bool>& enabled,
                        uint32_t title_id, uint64_t hash) {
  xe_patch_file file;
  if (!xe_patch_file_open(&file, text.data(), text.size())) {
    XELOGW("Patcher: {} does not say what it is for", name);
    return false;
  }
  if (file.title_id != title_id || !xe_patch_file_has_hash(&file, hash)) {
    return false;
  }
  if (!xe_patch_file_check(&file)) {
    XELOGE("Patcher: {} has an error, and none of it is applied", name);
    return false;
  }

  bool writable_code = false;
  xe_toml toml = file.toml;
  xe_patch patch;
  uint32_t count = 0;
  while (xe_patch_next(&toml, &count, &patch)) {
    if (patch.index < enabled.size() ? !enabled[patch.index] : !patch.enabled) {
      continue;
    }
    writable_code |= patch.writable_code;
    xe_toml writes = patch.writes;
    xe_patch_write write;
    while (xe_patch_next_write(&writes, &write)) {
      bytes_.resize(write.value.size * 3 + 8);
      const uint32_t size = static_cast<uint32_t>(
          xe_patch_write_bytes(&write, bytes_.data(), bytes_.size()));
      xe::BaseHeap* heap = memory->LookupHeap(write.address);
      uint32_t old_protect = 0;
      // Where the title has no memory there is nothing to patch.
      if (!size || !heap ||
          !heap->Protect(write.address, size,
                         kMemoryProtectRead | kMemoryProtectWrite,
                         &old_protect)) {
        XELOGW("Patcher: {} cannot write {} bytes at {:08X}", name, size,
               write.address);
        continue;
      }
      std::memcpy(memory->TranslateVirtual(write.address), bytes_.data(), size);
      heap->Protect(write.address, size, old_protect);
    }
  }
  return writable_code;
}

}  // namespace patcher
}  // namespace xe
