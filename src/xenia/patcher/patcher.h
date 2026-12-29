/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_PATCHER_H_
#define XENIA_PATCHER_H_

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "xenia/memory.h"

namespace xe {
namespace patcher {

// A .patch.toml, which libretro/core_patch_file.h reads.
struct PatchFile {
  std::string name;
  std::string text;
  // For each of its patches whether to apply it, where that is not up to what
  // the file says.
  std::vector<bool> enabled;
};

// The files built into the core that are for a title.
std::vector<PatchFile> BundledPatchFiles(uint32_t title_id);

class Patcher {
 public:
  explicit Patcher(std::filesystem::path patches_dir);

  // In place of the files of these names in the directory.
  void SetSelected(std::vector<PatchFile> files);

  // True if one of them needs the title's code to stay writable.
  bool ApplyPatchesForTitle(Memory* memory, uint32_t title_id,
                            std::optional<uint64_t> hash);

 private:
  bool ApplyFile(Memory* memory, const std::string& name, std::string_view text,
                 const std::vector<bool>& enabled, uint32_t title_id,
                 uint64_t hash);

  std::filesystem::path patches_dir_;
  std::vector<PatchFile> selected_;
  std::vector<uint8_t> bytes_;
};

}  // namespace patcher
}  // namespace xe
#endif
