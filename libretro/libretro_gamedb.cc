/*
 * Xenia Edge - Xbox 360 Emulator Libretro Core
 * Per-game data: the frame rate unlock list and the patch manager
 */

#include "libretro_gamedb.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

#include "libretro/core_utf8.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/xconfig.h"
#include "xenia/patcher/patch_db.h"
#include "xenia/patcher/patch_file_editor.h"
#include "xenia/vfs/iso_metadata.h"
#include "xenia/vfs/stfs_metadata.h"
#include "xenia/vfs/xbe_metadata.h"
#include "xenia/vfs/xex_metadata.h"
#include "xenia/vfs/zar_metadata.h"

// The unlock list, embedded by the selected build system.
extern const unsigned char xenia_libretro_framerate_unlock[];
extern const size_t xenia_libretro_framerate_unlock_size;

namespace gamedb {

namespace fs = std::filesystem;

static const char kUnlockFile[] = "xenia_framerate_unlock.txt";

static void install(const fs::path &path, const unsigned char *data,
                    size_t size) {
  std::error_code ec;
  if (fs::exists(path, ec)) return;
  if (xe::filesystem::WriteAllBytes(path, data, size))
    XELOGI("Wrote {}", path.string());
}

void install_files(const fs::path &root) {
  // Before a game's title id is read, which loads the game's own settings.
  xe::kernel::XConfig::SetTitleFolder(root / "config");
  std::error_code ec;
  fs::create_directories(root, ec);
  install(root / kUnlockFile, xenia_libretro_framerate_unlock,
          xenia_libretro_framerate_unlock_size);
}

// By the ISO, XEX, STFS, ZAR or XBE header, as the extension says.
static uint32_t title_id_by_extension(const fs::path &game_path) {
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
    // Unknown extension: every kind.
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
  return title_id;
}

static uint32_t find_title_id(const fs::path &game) {
  std::error_code ec;
  if (!fs::exists(game, ec)) return 0;
  if (uint32_t title_id = title_id_by_extension(game)) return title_id;
  // It goes by the extension, and an XBLA package renamed to .xex (to get
  // past RetroArch's file filter) is read as an XEX and gives nothing: every
  // kind then, whatever the name (Minecraft, NNshi)
  if (auto m = xe::vfs::ExtractStfsMetadata(game)) return m->title_id;
  if (auto m = xe::vfs::ExtractXexMetadata(game)) return m->title_id;
  if (auto m = xe::vfs::ExtractZarMetadata(game)) return m->title_id;
  if (auto m = xe::vfs::ExtractIsoMetadata(game)) return m->title_id;
  if (auto m = xe::vfs::ExtractXbeMetadata(game)) return m->title_id;
  return 0;
}

uint32_t title_id_of(const fs::path &game) {
  const uint32_t title_id = find_title_id(game);
  xe::kernel::XConfig::LoadTitleSettings(title_id);
  return title_id;
}

// ---- Unlock Framerate -----------------------------------------------------

Unlock unlock_for(const fs::path &root, uint32_t title_id) {
  if (!title_id) return Unlock::kNone;
  // Read whole through the frontend's file system, then a line at a time.
  const std::string text = xe::filesystem::ReadAllText(root / kUnlockFile);
  std::string line;
  Unlock section = Unlock::kNone;
  size_t position = 0, line_length;
  while (const char *line_text = xe_utf8_next_line(
             text.data(), text.size(), &position, &line_length, 0)) {
    line.assign(line_text, line_length);
    if (auto hash = line.find('#'); hash != std::string::npos)
      line.erase(hash);
    while (!line.empty() && isspace(static_cast<unsigned char>(line.back())))
      line.pop_back();
    size_t start = 0;
    while (start < line.size() &&
           isspace(static_cast<unsigned char>(line[start])))
      ++start;
    line.erase(0, start);
    if (line.empty()) continue;
    if (line[0] == '[') {
      std::string name;
      for (char c : line)
        if (isalnum(static_cast<unsigned char>(c)))
          name += static_cast<char>(tolower(static_cast<unsigned char>(c)));
      section = name == "30fps"      ? Unlock::k30to60
                : name == "60fps"    ? Unlock::k60to120
                : name == "uncapped" ? Unlock::kUncapped
                                     : Unlock::kNone;
      continue;
    }
    if (section == Unlock::kNone) continue;
    if (strtoul(line.c_str(), nullptr, 16) == title_id) return section;
  }
  return Unlock::kNone;
}

// ---- Patch Manager --------------------------------------------------------

static std::vector<xe::patcher::PatchSourceFile> s_files;
static std::vector<PatchOption> s_options;

static uint32_t fnv1a(const char *text, size_t size, uint32_t h) {
  size_t i;
  for (i = 0; i < size; ++i) {
    h ^= (unsigned char)text[i];
    h *= 16777619u;
  }
  return h;
}

const std::vector<PatchOption> &patches() { return s_options; }

void forget_patches() {
  s_files.clear();
  s_options.clear();
}

const std::vector<PatchOption> &find_patches(uint32_t title_id,
                                             std::optional<uint64_t> hash) {
  forget_patches();
  for (auto &file : xe::patcher::EnumerateBundledPatchesForTitle(title_id)) {
    const auto &hashes = file.entry.hashes;
    if (hash && std::find(hashes.begin(), hashes.end(), *hash) == hashes.end())
      continue;
    s_files.push_back(std::move(file));
  }
  for (size_t f = 0; f < s_files.size(); ++f) {
    // As the editor reads them, which is the order SetEnabled counts in
    xe::patcher::PatchFileEditor editor(s_files[f].toml_content, fs::path());
    const auto &list = editor.patches();
    for (size_t i = 0; i < list.size(); ++i) {
      PatchOption option;
      char key[64];
      // Keyed by file and patch name, so an update that adds or reorders
      // patches keeps each one's setting
      // "zpatch": sorted after every other option in the .opt file (NNshi)
      uint32_t hash = fnv1a(s_files[f].filename.data(),
                            s_files[f].filename.size(), 2166136261u);
      hash = fnv1a("/", 1, hash);
      hash = fnv1a(list[i].name.data(), list[i].name.size(), hash);
      snprintf(key, sizeof(key), "xenia_zpatch_%08x", hash);
      option.key = key;
      option.label = list[i].name;
      if (s_files.size() > 1)
        option.label = xe::patcher::PatchDisplayName(s_files[f]) + ": " +
                       option.label;
      option.info = list[i].description;
      if (!list[i].author.empty())
        option.info += (option.info.empty() ? "By " : " By ") + list[i].author;
      option.file = f;
      option.index = i;
      option.default_on = list[i].is_enabled;
      s_options.push_back(std::move(option));
    }
  }
  if (!s_options.empty())
    XELOGI("Patch Manager: {} patches in {} file(s) for {:08X}",
           s_options.size(), s_files.size(), title_id);
  return s_options;
}

void write_patch_files_impl(const fs::path &patches_dir,
                            const std::vector<bool> &values) {
  for (size_t f = 0; f < s_files.size(); ++f) {
    xe::patcher::PatchFileEditor editor(s_files[f].toml_content,
                                        patches_dir / s_files[f].filename);
    for (size_t o = 0; o < s_options.size() && o < values.size(); ++o) {
      if (s_options[o].file != f) continue;
      editor.SetEnabled(s_options[o].index, values[o]);
    }
  }
}

}  // namespace gamedb
