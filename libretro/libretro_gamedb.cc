/*
 * Xenia Edge - Xbox 360 Emulator Libretro Core
 * Per-game data: the frame rate unlock list and the patch manager
 */

#include "libretro_gamedb.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>

#include "libretro/core_utf8.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/utf8.h"
#include "xenia/kernel/xconfig.h"
#include "xenia/xbox.h"
#include "libretro/core_patch_file.h"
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

// Of each kind of file a game comes in, or 0.
static uint32_t of_iso(const fs::path &game) {
  return xe::vfs::ReadIsoTitleId(game).value_or(0);
}
static uint32_t of_xex(const fs::path &game) {
  return xe::vfs::ReadXexTitleId(game).value_or(0);
}
static uint32_t of_zar(const fs::path &game) {
  return xe::vfs::ReadZarTitleId(game).value_or(0);
}
// An original Xbox game: an executable, a disc or a package.
static uint32_t of_xbe(const fs::path &game) {
  const auto xbe = xe::vfs::ExtractXbeMetadata(game);
  return xbe ? xbe->title_id : 0;
}
static uint32_t of_package(const fs::path &game) {
  const auto package = xe::vfs::ExtractStfsMetadata(game);
  if (!package) return 0;
  // An Xbox Original package is configured as the game its executable names,
  // as the library lists it, or not at all.
  return package->content_type == uint32_t(xe::XContentType::kXboxTitle)
             ? of_xbe(game)
             : package->title_id;
}

static uint32_t find_title_id(const fs::path &game) {
  std::error_code ec;
  if (!fs::exists(game, ec)) return 0;
  const std::string ext = xe::path_to_utf8(game.extension());
  const auto is = [&ext](const char *other) {
    return xe::utf8::equal_case(ext, other);
  };
  uint32_t title_id = 0;
  if (is(".iso")) {
    title_id = of_iso(game);
  } else if (is(".xbe")) {
    title_id = of_xbe(game);
  } else if (is(".zar")) {
    title_id = of_zar(game);
  } else if (is(".xex")) {
    title_id = of_xex(game);
  }
  // Any other name, or one that is wrong, as that of an XBLA package renamed
  // to .xex to get past RetroArch's file filter: every kind then (Minecraft,
  // NNshi)
  for (const auto read : {of_package, of_xex, of_zar, of_iso, of_xbe}) {
    if (title_id) break;
    title_id = read(game);
  }
  return title_id;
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

static std::vector<xe::patcher::PatchFile> s_files;
static std::vector<PatchOption> s_options;

static uint32_t fnv1a(const std::string &text, uint32_t h) {
  for (const char c : text) {
    h ^= (unsigned char)c;
    h *= 16777619u;
  }
  return h;
}

static std::string text_of(const xe_toml_value &value) {
  std::string text(value.size, '\0');
  text.resize(xe_toml_string(&value, text.data(), text.size()));
  return text;
}

// The file's name between "<title id> - " and ".patch.toml".
static std::string display_name(const std::string &file) {
  const size_t dash = file.find(" - ");
  const size_t start = dash == std::string::npos ? 0 : dash + 3;
  return file.substr(start, file.rfind(".patch.toml") - start);
}

const std::vector<PatchOption> &patches() { return s_options; }

void forget_patches() {
  s_files.clear();
  s_options.clear();
}

const std::vector<PatchOption> &find_patches(uint32_t title_id,
                                             std::optional<uint64_t> hash) {
  forget_patches();
  s_files = xe::patcher::BundledPatchFiles(title_id);
  std::erase_if(s_files, [hash](const xe::patcher::PatchFile &file) {
    xe_patch_file head;
    return !xe_patch_file_open(&head, file.text.data(), file.text.size()) ||
           (hash && !xe_patch_file_has_hash(&head, *hash));
  });
  for (size_t f = 0; f < s_files.size(); ++f) {
    const std::string &file_name = s_files[f].name;
    xe_patch_file head;
    xe_patch patch;
    uint32_t count = 0;
    xe_patch_file_open(&head, s_files[f].text.data(), s_files[f].text.size());
    while (xe_patch_next(&head.toml, &count, &patch)) {
      PatchOption option;
      char key[64];
      const std::string author = text_of(patch.author);
      option.label = text_of(patch.name);
      // Keyed by file and patch name, so an update that adds or reorders
      // patches keeps each one's setting
      // "zpatch": sorted after every other option in the .opt file (NNshi)
      snprintf(key, sizeof(key), "xenia_zpatch_%08x",
               fnv1a(option.label, fnv1a("/", fnv1a(file_name, 2166136261u))));
      option.key = key;
      if (s_files.size() > 1)
        option.label = display_name(file_name) + ": " + option.label;
      option.info = text_of(patch.description);
      if (!author.empty())
        option.info += (option.info.empty() ? "By " : " By ") + author;
      option.file = f;
      option.default_on = patch.enabled;
      s_options.push_back(std::move(option));
    }
  }
  if (!s_options.empty())
    XELOGI("Patch Manager: {} patches in {} file(s) for {:08X}",
           s_options.size(), s_files.size(), title_id);
  return s_options;
}

std::vector<xe::patcher::PatchFile> selected_patches(
    bool (*enabled)(const PatchOption &)) {
  std::vector<xe::patcher::PatchFile> files = s_files;
  for (const PatchOption &option : s_options)
    files[option.file].enabled.push_back(enabled(option));
  return files;
}

}  // namespace gamedb
