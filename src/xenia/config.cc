/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "config.h"

#include <algorithm>
#include <optional>
#include <sstream>
#include <string_view>

#include "third_party/fmt/include/fmt/format.h"
#include "libretro/core_utf8.h"
#include "xenia/base/assert.h"
#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/base/string_buffer.h"
#include "xenia/base/system.h"
#include "xenia/emulator.h"
#include "xenia/ui/config_helpers.h"
#include "xenia/vfs/iso_metadata.h"
#include "xenia/vfs/stfs_metadata.h"
#include "xenia/vfs/xbe_metadata.h"
#include "xenia/vfs/xex_metadata.h"
#include "xenia/vfs/zar_metadata.h"

toml::parse_result ParseFile(const std::filesystem::path& filename) {
  return toml::parse_file(xe::path_to_utf8(filename));
}

CmdVar(config, "", "Specifies the target config to load.");

DEFINE_uint32(
    defaults_date, 0,
    "Do not modify - internal version of the default values in the config, for "
    "seamless updates if default value of any option is changed.",
    "Config");

namespace config {
std::string config_name = "xenia-edge.config.toml";
std::filesystem::path config_folder;
std::string game_config_suffix = ".config.toml";

// Empty for none, and for XeFu's, which every original Xbox game would
// otherwise share.
std::filesystem::path GetGameConfigPath(uint32_t title_id) {
  if (!title_id || title_id == xe::kXeFuTitleId) {
    return {};
  }
  return config_folder / "config" /
         (fmt::format("{:08X}", title_id) + game_config_suffix);
}
toml::parse_result ParseConfig(const std::filesystem::path& config_path) {
  try {
    return ParseFile(config_path);
  } catch (toml::parse_error& e) {
    xe::FatalError(fmt::format("Failed to parse config file '{}':\n\n{}",
                               config_path, e.what()));
    return toml::parse_result();
  }
}
// Loads an old value a same-name alias maps to one of the cvar's new type into
// a game config. True if an alias applied.
static bool LoadAliasedGameConfigValue(cvar::IConfigVar* config_var,
                                       const toml::node& node) {
  std::optional<std::string_view> value = node.value<std::string_view>();
  if (!value) {
    return false;
  }
  for (const auto& alias : xe::ui::GetCvarAliases()) {
    if (alias.old_name != config_var->name() ||
        alias.new_name != alias.old_name || alias.old_value != *value) {
      continue;
    }
    if (dynamic_cast<cvar::ConfigVar<bool>*>(config_var)) {
      toml::value new_value(alias.new_value == "true");
      config_var->LoadGameConfigValue(&new_value);
    } else {
      toml::value new_value(alias.new_value);
      config_var->LoadGameConfigValue(&new_value);
    }
    return true;
  }
  return false;
}
uint32_t LoadGameConfigForFile(const std::filesystem::path& game_path) {
  if (game_path.empty() || !std::filesystem::exists(game_path)) {
    return 0;
  }

  std::string ext = xe::path_to_utf8(game_path.extension());
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return std::tolower(c); });

  uint32_t title_id = 0;

  if (ext == ".iso") {
    if (auto metadata = xe::vfs::ExtractIsoMetadata(game_path)) {
      title_id = metadata->title_id;
    } else if (auto xbe = xe::vfs::ExtractXbeMetadata(game_path)) {
      // An original Xbox disc.
      title_id = xbe->title_id;
    }
  } else if (ext == ".xbe") {
    if (auto metadata = xe::vfs::ExtractXbeMetadata(game_path)) {
      title_id = metadata->title_id;
    }
  } else if (ext == ".zar") {
    if (auto metadata = xe::vfs::ExtractZarMetadata(game_path)) {
      title_id = metadata->title_id;
    }
  } else if (ext == ".xex") {
    if (auto metadata = xe::vfs::ExtractXexMetadata(game_path)) {
      title_id = metadata->title_id;
    }
  } else {
    // Unknown extension - try all formats.
    if (auto metadata = xe::vfs::ExtractStfsMetadata(game_path)) {
      title_id = metadata->title_id;
      // An Xbox Original package is configured as the game its executable
      // names, as the library lists it, or not at all.
      if (metadata->content_type == uint32_t(xe::XContentType::kXboxTitle)) {
        const auto xbe = xe::vfs::ExtractXbeMetadata(game_path);
        title_id = xbe ? xbe->title_id : 0;
      }
    } else if (auto metadata = xe::vfs::ExtractXexMetadata(game_path)) {
      title_id = metadata->title_id;
    } else if (auto metadata = xe::vfs::ExtractZarMetadata(game_path)) {
      title_id = metadata->title_id;
    } else if (auto metadata = xe::vfs::ExtractIsoMetadata(game_path)) {
      title_id = metadata->title_id;
    } else if (auto metadata = xe::vfs::ExtractXbeMetadata(game_path)) {
      // An original Xbox disc, which launches whatever its extension.
      title_id = metadata->title_id;
    }
  }

  if (!cvar::ConfigVars) {
    return title_id;
  }

  // Drop the previous title's overrides so cvars revert to base config + the
  // new title's overrides only.
  for (auto& it : *cvar::ConfigVars) {
    static_cast<cvar::IConfigVar*>(it.second)->ClearGameConfigValue();
  }

  if (title_id == 0) {
    XELOGI("Could not extract title_id from: {}", xe::path_to_utf8(game_path));
    return 0;
  }

  XELOGI("Extracted title_id {:08X} from: {}", title_id,
         xe::path_to_utf8(game_path));

  // Load the game config directly into cvars.
  const auto game_config_path = GetGameConfigPath(title_id);
  if (game_config_path.empty() || !std::filesystem::exists(game_config_path)) {
    return title_id;
  }

  try {
    const auto config = ParseConfig(game_config_path);
    XELOGI("Loading game config: {}", xe::path_to_utf8(game_config_path));

    size_t override_count = 0;
    for (auto& it : *cvar::ConfigVars) {
      auto config_var = static_cast<cvar::IConfigVar*>(it.second);
      toml::path config_key =
          toml::path(config_var->category() + "." + config_var->name());

      const auto config_key_node = config.at_path(config_key);
      if (config_key_node) {
        if (!LoadAliasedGameConfigValue(config_var, *config_key_node.node())) {
          config_var->LoadGameConfigValue(config_key_node.node());
        }
        override_count++;

        std::stringstream ss;
        ss << config_key_node;
        XELOGI("  {} = {}", config_var->name(), ss.str());
      }
    }

    XELOGI("Applied {} game config override(s)", override_count);
  } catch (const std::exception& e) {
    XELOGE("Failed to parse game config {}: {}",
           xe::path_to_utf8(game_config_path), e.what());
  }

  return title_id;
}

void SaveGameConfig(uint32_t title_id, const toml::table& config_table) {
  const auto game_config_path = GetGameConfigPath(title_id);
  if (game_config_path.empty()) {
    XELOGW("Not saving a game config for title {:08X}", title_id);
    return;
  }

  try {
    xe::filesystem::CreateParentFolder(game_config_path);
    // toml++ writes to a stream, so the text is made in memory and goes to
    // the file through the frontend's file system in one write.
    std::ostringstream file;
    file << "# Game-specific config overrides\n";
    file << "# Title ID: " << fmt::format("{:08X}", title_id) << "\n\n";
    file << config_table << "\n";
    if (!xe::filesystem::WriteAllText(game_config_path, file.str())) {
      throw std::runtime_error("Failed to open file for writing");
    }

    XELOGI("Saved game config for title {:08X}", title_id);
  } catch (const std::exception& e) {
    XELOGE("Failed to save game config {}: {}",
           xe::path_to_utf8(game_config_path), e.what());
    throw;
  }
}

// Resolves a possibly dotted category ("GPU.Debug") to a nested table, creating
// intermediates. toml::path splits on '.', so a table stored under the literal
// key "GPU.Debug" would never be found on load.
toml::table* ResolveSectionTable(toml::table& root, std::string_view section) {
  toml::table* table = &root;
  size_t start = 0;
  while (true) {
    size_t dot = section.find('.', start);
    std::string key(section.substr(
        start, dot == std::string_view::npos ? dot : dot - start));
    if (key.empty()) {
      return nullptr;
    }
    if (!table->contains(key)) {
      table->insert(key, toml::table{});
    }
    table = (*table)[key].as_table();
    if (!table || dot == std::string_view::npos) {
      return table;
    }
    start = dot + 1;
  }
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, const std::string& value) {
  const uint32_t title_id = emulator ? emulator->game_config_title_id() : 0;
  if (!title_id) {
    return;
  }

  toml::table config_table = LoadGameConfig(title_id);

  auto* section_table = ResolveSectionTable(config_table, section);
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, bool value) {
  const uint32_t title_id = emulator ? emulator->game_config_title_id() : 0;
  if (!title_id) {
    return;
  }

  toml::table config_table = LoadGameConfig(title_id);

  auto* section_table = ResolveSectionTable(config_table, section);
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, int32_t value) {
  const uint32_t title_id = emulator ? emulator->game_config_title_id() : 0;
  if (!title_id) {
    return;
  }

  toml::table config_table = LoadGameConfig(title_id);

  auto* section_table = ResolveSectionTable(config_table, section);
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, uint32_t value) {
  const uint32_t title_id = emulator ? emulator->game_config_title_id() : 0;
  if (!title_id) {
    return;
  }

  toml::table config_table = LoadGameConfig(title_id);

  auto* section_table = ResolveSectionTable(config_table, section);
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, double value) {
  const uint32_t title_id = emulator ? emulator->game_config_title_id() : 0;
  if (!title_id) {
    return;
  }

  toml::table config_table = LoadGameConfig(title_id);

  auto* section_table = ResolveSectionTable(config_table, section);
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

toml::table LoadGameConfig(uint32_t title_id) {
  const auto game_config_path = GetGameConfigPath(title_id);

  toml::table config_table;
  if (!game_config_path.empty() && std::filesystem::exists(game_config_path)) {
    try {
      config_table = toml::parse_file(xe::path_to_utf8(game_config_path));
    } catch (const std::exception& e) {
      XELOGE("Failed to parse game config {}: {}",
             xe::path_to_utf8(game_config_path), e.what());
    }
  }
  return config_table;
}
}  // namespace config
