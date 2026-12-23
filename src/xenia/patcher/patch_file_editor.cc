/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "libretro/core_name_rules.h"
#include "libretro/core_utf8.h"
#include "xenia/patcher/patch_file_editor.h"

#include <system_error>
#include <utility>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wabsolute-value"
#endif
#include "third_party/tomlplusplus/toml.hpp"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"

namespace xe {
namespace patcher {

PatchFileEditor::PatchFileEditor(std::string_view source_text,
                                 std::filesystem::path storage_path)
    : storage_path_(std::move(storage_path)) {
  {
    size_t position = 0, line_length;
    while (const char* line = xe_utf8_next_line(
               source_text.data(), source_text.size(), &position, &line_length,
               0)) {
      lines_.emplace_back(line, line_length);
    }
  }

  toml::table root;
  try {
    root = toml::parse(source_text);
  } catch (const std::exception& e) {
    XELOGE("PatchFileEditor: failed to parse {}: {}",
           xe::path_to_utf8(storage_path_), e.what());
    return;
  }

  auto* arr = root["patch"].as_array();
  if (!arr) {
    return;
  }
  for (const auto& node : *arr) {
    auto* tbl = node.as_table();
    if (!tbl) {
      continue;
    }
    PatchEntry info;
    if (auto v = (*tbl)["name"].value<std::string>()) {
      info.name = *v;
    }
    if (auto v = (*tbl)["desc"].value<std::string>()) {
      info.description = *v;
    }
    if (auto v = (*tbl)["author"].value<std::string>()) {
      info.author = *v;
    }
    if (auto v = (*tbl)["is_enabled"].value<bool>()) {
      info.is_enabled = *v;
    }
    patches_.push_back(std::move(info));
  }
}

bool PatchFileEditor::UpdateEnabledLine(size_t patch_index, bool new_value) {
  // Lines are told apart by libretro/core_name_rules.h.
  std::vector<size_t> enabled_lines;
  bool in_patch = false;
  for (size_t i = 0; i < lines_.size(); ++i) {
    const std::string& line = lines_[i];
    switch (xe_rule_patch_line(line.data(), line.size())) {
      case XE_PATCH_LINE_PATCH:
        in_patch = true;
        break;
      case XE_PATCH_LINE_SECTION:
        in_patch = false;
        break;
      case XE_PATCH_LINE_IS_ENABLED:
        if (in_patch) {
          enabled_lines.push_back(i);
        }
        break;
      default:
        break;
    }
  }
  if (patch_index >= enabled_lines.size()) {
    return false;
  }
  // Only the value changes: what is before and after it, a comment or the
  // \r of a CRLF line, stays.
  std::string& line = lines_[enabled_lines[patch_index]];
  size_t value_length;
  const size_t value =
      xe_rule_patch_enabled_value(line.data(), line.size(), &value_length);
  if (!value) {
    return false;
  }
  line.replace(value, value_length, new_value ? "true" : "false");
  return true;
}

bool PatchFileEditor::Save() const {
  std::error_code ec;
  std::filesystem::create_directories(storage_path_.parent_path(), ec);
  // Joined once, at its full size, and written in one go through the
  // frontend's file system.
  size_t size = lines_.empty() ? 0 : lines_.size() - 1;
  for (const std::string& line : lines_) {
    size += line.size();
  }
  std::string text;
  text.reserve(size);
  for (size_t i = 0; i < lines_.size(); ++i) {
    text += lines_[i];
    if (i + 1 < lines_.size()) {
      text += '\n';
    }
  }
  if (!xe::filesystem::WriteAllText(storage_path_, text)) {
    XELOGE("PatchFileEditor: failed to write {}",
           xe::path_to_utf8(storage_path_));
    return false;
  }
  return true;
}

bool PatchFileEditor::SetEnabled(size_t index, bool value) {
  if (storage_path_.empty()) {
    XELOGE("PatchFileEditor: no storage path; cannot save");
    return false;
  }
  if (!UpdateEnabledLine(index, value)) {
    XELOGE("PatchFileEditor: failed to flip is_enabled for patch #{}",
           index + 1);
    return false;
  }
  if (!Save()) {
    return false;
  }
  if (index < patches_.size()) {
    patches_[index].is_enabled = value;
  }
  return true;
}

}  // namespace patcher
}  // namespace xe
