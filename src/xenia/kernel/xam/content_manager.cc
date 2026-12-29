/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/content_manager.h"

#include "libretro/core_content_name.h"
#include "libretro/core_file.h"
#include "libretro/core_name_rules.h"
#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xfile.h"
#include "xenia/kernel/xobject.h"
#include "xenia/vfs/devices/host_path_device.h"
#include "xenia/vfs/devices/xcontent_container_device.h"

DECLARE_int32(license_mask);

namespace xe {
namespace kernel {
namespace xam {

static const char* kGameContentHeaderDirName = "Headers";
static const char* kSpaFilename = "spa.bin";

static int content_device_id_ = 0;

ContentPackage::ContentPackage(KernelState* kernel_state,
                               const std::string_view root_name,
                               const XCONTENT_AGGREGATE_DATA& data,
                               const std::filesystem::path& package_path,
                               const std::string_view root_path)
    : kernel_state_(kernel_state),
      root_name_(root_name),
      package_path_(package_path),
      license_(cvars::license_mask) {
  device_path_ = fmt::format("\\Device\\Content\\{0}\\", ++content_device_id_);
  content_data_ = data;

  auto fs = kernel_state_->file_system();
  if (std::filesystem::is_directory(package_path)) {
    auto device = std::make_unique<vfs::HostPathDevice>(device_path_,
                                                        package_path, false);
    mounted_ = device->Initialize();
    fs->RegisterDevice(std::move(device));
  } else {
    // A title can install content by copying the package file itself, so a
    // package is either an extracted directory or a container.
    auto device = vfs::XContentContainerDevice::CreateContentDevice(
        device_path_, package_path);
    if (device && device->Initialize()) {
      license_ = device->license_mask();
      mounted_ = true;
      fs->RegisterDevice(std::move(device));
    } else {
      XELOGE("{}: Cannot mount content container {}", __func__, package_path);
    }
  }
  fs->RegisterSymbolicLink(root_name_ + ":",
                           xe::utf8::join_guest_paths(device_path_, root_path));
}

ContentPackage::~ContentPackage() {
  auto fs = kernel_state_->file_system();
  fs->UnregisterSymbolicLink(root_name_ + ":");
  fs->UnregisterDevice(device_path_);
}

void ContentPackage::LoadPackageLicenseMask(
    const std::filesystem::path header_path) {
  std::unique_ptr<xe_file, decltype(&xe_file_close)> file(
      xe_file_open(xe::path_to_utf8(header_path).c_str()), &xe_file_close);
  uint32_t license;
  if (file && xe_file_read(file.get(), sizeof(XCONTENT_AGGREGATE_DATA),
                           &license, sizeof(license))) {
    license_ = license;
  }
}

// Whether a package's file name, the title's, names one entry of the
// directory packages are kept in. Every path made from one is checked with
// this first: the path is created, opened and deleted with all it holds.
static bool NameIsOneEntry(const std::string_view file_name) {
  const auto name = xe::string_util::trim_view(file_name);
  return xe_content_name_ok(name.data(), name.size()) != 0;
}

ContentManager::ContentManager(KernelState* kernel_state,
                               const std::filesystem::path& root_path)
    : kernel_state_(kernel_state), root_path_(root_path) {}

ContentManager::~ContentManager() {
  // Those the title left open.
  for (ContentPackage* package; open_packages_.Pop(&package);) {
    delete package;
  }
}

std::filesystem::path ContentManager::ResolvePackageRoot(
    uint64_t xuid, uint32_t title_id, XContentType content_type) const {
  if (title_id == kCurrentlyRunningTitleId) {
    title_id = kernel_state_->title_id();
  }

  auto xuid_str = fmt::format("{:016X}", xuid);
  auto title_id_str = fmt::format("{:08X}", title_id);
  auto content_type_str =
      fmt::format("{:08X}", static_cast<uint32_t>(content_type));

  // Package root path:
  // content_root/title_id/content_type/
  return root_path_ / xuid_str / title_id_str / content_type_str;
}

// FATX is case-insensitive, so on a case-sensitive host filesystem (Linux)
// fall back to a package directory that differs only in case.
static std::filesystem::path ResolveNameInsensitive(
    const std::filesystem::path& parent, const std::string_view name) {
  std::error_code ec;
  for (const auto& child : std::filesystem::directory_iterator(parent, ec)) {
    if (xe::utf8::equal_case(xe::path_to_utf8(child.path().filename()), name)) {
      return child.path();
    }
  }
  return {};
}

std::filesystem::path ContentManager::ResolvePackagePath(
    const uint64_t xuid, const XCONTENT_AGGREGATE_DATA& data) {
  // Content path:
  // content_root/title_id/content_type/data_file_name/
  auto get_package_path = [&, data](const uint32_t title_id) {
    uint64_t used_xuid =
        (data.xuid != -1 && data.xuid != 0) ? data.xuid.get() : xuid;

    // All DLCs are stored in common directory, so we need to override xuid for
    // them and probably some other types.
    if (data.content_type == XContentType::kMarketplaceContent) {
      used_xuid = 0;
    }

    auto package_root =
        ResolvePackageRoot(used_xuid, title_id, data.content_type);
    std::string final_name = xe::string_util::trim(data.file_name());
    std::filesystem::path package_path = package_root / xe::to_path(final_name);

    if (!std::filesystem::exists(package_path)) {
      auto existing = ResolveNameInsensitive(package_root, final_name);
      if (!existing.empty()) {
        package_path = existing;
      }
    }

    return package_path;
  };

  if (data.content_type == XContentType::kPublisher) {
    // The title's own first, and then any other of its publisher's.
    for (const uint32_t title_id : FindPublisherTitleIds(xuid, data.title_id)) {
      auto package_path = get_package_path(title_id);
      std::error_code ec;
      if (std::filesystem::exists(package_path, ec)) {
        return package_path;
      }
    }
  }

  // Default handling for current title
  return get_package_path(data.title_id);
}

std::filesystem::path ContentManager::ResolvePackageHeaderPath(
    const std::string_view file_name, uint64_t xuid, uint32_t title_id,
    const XContentType content_type) const {
  if (title_id == kCurrentlyRunningTitleId) {
    title_id = kernel_state_->title_id();
  }

  if (content_type == XContentType::kMarketplaceContent) {
    xuid = 0;
  }

  auto xuid_str = fmt::format("{:016X}", xuid);
  auto title_id_str = fmt::format("{:08X}", title_id);
  auto content_type_str = fmt::format("{:08X}", uint32_t(content_type));
  std::string final_name =
      xe::string_util::trim(std::string(file_name)) + ".header";

  // Header root path:
  // content_root/xuid/title_id/Headers/content_type/
  return root_path_ / xuid_str / title_id_str / kGameContentHeaderDirName /
         content_type_str / final_name;
}

std::vector<uint32_t> ContentManager::FindPublisherTitleIds(
    const uint64_t xuid, uint32_t base_title_id) const {
  std::vector<uint32_t> title_ids = {base_title_id};
  if (base_title_id == kCurrentlyRunningTitleId) {
    base_title_id = kernel_state_->title_id();
  }
  const auto type_name =
      fmt::format("{:08X}", static_cast<uint32_t>(XContentType::kPublisher));
  // A publisher's titles are the directories whose name begins with its id.
  for (const auto& entry : xe::filesystem::ListDirectories(
           root_path_ / fmt::format("{:016X}", xuid))) {
    const std::string name = xe::path_to_utf8(entry.name);
    if (!xe_rule_hex_name(name.data(), name.size(), 8, 1)) {
      continue;
    }
    const auto title_id = xe::string_util::from_string<uint32_t>(name, true);
    std::error_code ec;
    if (title_id != base_title_id && title_id >> 16 == base_title_id >> 16 &&
        std::filesystem::exists(entry.path / entry.name / type_name, ec)) {
      title_ids.push_back(title_id);
    }
  }
  return title_ids;
}

std::vector<XCONTENT_AGGREGATE_DATA> ContentManager::ListContent(
    const uint32_t device_id, const uint64_t xuid, const uint32_t title_id,
    const XContentType content_type) const {
  std::vector<XCONTENT_AGGREGATE_DATA> result;

  std::vector<uint32_t> title_ids = {title_id};

  if (content_type == XContentType::kPublisher) {
    title_ids = FindPublisherTitleIds(xuid, title_id);
  }

  for (const uint32_t title_id : title_ids) {
    // Search path:
    // content_root/xuid/title_id/type_name/*
    auto package_root = ResolvePackageRoot(xuid, title_id, content_type);
    auto file_infos = xe::filesystem::ListFiles(package_root);

    for (const auto& file_info : file_infos) {
      XCONTENT_AGGREGATE_DATA content_data;
      if (XSUCCEEDED(ReadContentHeaderFile(xe::path_to_utf8(file_info.name),
                                           xuid, title_id, content_type,
                                           content_data))) {
        // It is opened by the name it has here, whatever its header says.
        content_data.set_file_name(xe::path_to_utf8(file_info.name));
        content_data.device_id = device_id;
        content_data.content_type = content_type;
        result.emplace_back(std::move(content_data));
        continue;
      }

      std::u16string display_name = xe::path_to_utf16(file_info.name);
      if (file_info.type != xe::filesystem::FileInfo::Type::kDirectory) {
        // A title can install content by copying the package file itself, so
        // take the name a container carries instead of the extracted layout's
        // directory name.
        auto header = vfs::XContentContainerDevice::ReadContainerHeader(
            file_info.path / file_info.name);
        if (!header || !header->content_header.is_magic_valid()) {
          continue;
        }
        auto container_name =
            vfs::XContentContainerDevice::ContentDataFromHeader(*header)
                .display_name();
        if (!container_name.empty()) {
          display_name = container_name;
        }
      }

      content_data.device_id = device_id;
      content_data.content_type = content_type;
      content_data.set_display_name(display_name);
      content_data.set_file_name(xe::path_to_utf8(file_info.name));
      content_data.title_id = title_id;
      content_data.xuid = xuid;
      result.emplace_back(std::move(content_data));
    }
  }
  return result;
}

std::vector<XCONTENT_AGGREGATE_DATA> ContentManager::ListContentODD(
    const uint32_t device_id, const uint64_t xuid, const uint32_t title_id,
    const XContentType content_type) const {
  std::vector<XCONTENT_AGGREGATE_DATA> result;

  auto xuid_str = fmt::format("{:016X}", xuid);
  auto title_id_str = fmt::format("{:08X}", title_id);
  auto content_type_str =
      fmt::format("{:08X}", static_cast<uint32_t>(content_type));

  const std::string game_content_path =
      fmt::format("{}\\content\\{}\\{}\\{}", kernel_state_->title_mount_path_,
                  xuid_str, title_id_str, content_type_str);

  auto entry = kernel_state_->file_system()->ResolvePath(game_content_path);

  if (!entry) {
    return {};
  }

  for (const auto& child : entry->children()) {
    XCONTENT_AGGREGATE_DATA content_data;

    content_data.device_id = device_id;
    content_data.content_type = content_type;
    content_data.set_display_name(xe::path_to_utf16(child->name()));
    content_data.set_file_name(xe::path_to_utf8(child->name()));
    content_data.title_id = title_id;
    content_data.xuid = xuid;
    result.emplace_back(std::move(content_data));
  }

  return result;
}

std::unique_ptr<ContentPackage> ContentManager::ResolvePackage(
    const std::string_view root_name, const uint64_t xuid,
    const XCONTENT_AGGREGATE_DATA& data, const uint32_t disc_number) {
  if (!NameIsOneEntry(data.file_name())) {
    return nullptr;
  }
  auto package_path = ResolvePackagePath(xuid, data);
  if (!std::filesystem::exists(package_path)) {
    return nullptr;
  }

  auto global_lock = global_critical_region_.Acquire();

  // A multi-disc title's update ships as one package holding a discNNN
  // directory per disc; mount the one this disc needs.
  const std::string root_path =
      disc_number != -1 ? fmt::format("disc{:03}", disc_number) : "";

  auto package = std::make_unique<ContentPackage>(
      kernel_state_, root_name, data, package_path, root_path);
  if (!package->is_mounted()) {
    return nullptr;
  }
  return package;
}

bool ContentManager::ContentExists(const uint64_t xuid,
                                   const XCONTENT_AGGREGATE_DATA& data) {
  if (!NameIsOneEntry(data.file_name())) {
    return false;
  }
  auto path = ResolvePackagePath(xuid, data);
  return std::filesystem::exists(path);
}

X_RESULT ContentManager::WriteContentHeaderFile(const uint64_t xuid,
                                                XCONTENT_AGGREGATE_DATA data) {
  if (!NameIsOneEntry(data.file_name())) {
    return X_ERROR_INVALID_NAME;
  }
  if (data.title_id == -1) {
    data.title_id = kernel_state_->title_id();
  }
  if (data.xuid == -1) {
    data.xuid = xuid;
  }
  uint64_t used_xuid =
      (data.xuid != -1 && data.xuid != 0) ? data.xuid.get() : xuid;

  auto header_path = ResolvePackageHeaderPath(data.file_name(), used_xuid,
                                              data.title_id, data.content_type);
  std::error_code ec;
  std::filesystem::create_directories(header_path.parent_path(), ec);
  return xe::filesystem::WriteAllBytes(header_path, &data, sizeof(data))
             ? X_STATUS_SUCCESS
             : X_STATUS_ACCESS_DENIED;
}

X_RESULT ContentManager::ReadContentHeaderFile(
    const std::string_view file_name, const uint64_t xuid,
    const uint32_t title_id, XContentType content_type,
    XCONTENT_AGGREGATE_DATA& data) const {
  if (!NameIsOneEntry(file_name)) {
    return X_ERROR_INVALID_NAME;
  }
  const auto path =
      ResolvePackageHeaderPath(file_name, xuid, title_id, content_type);
  std::unique_ptr<xe_file, decltype(&xe_file_close)> file(
      xe_file_open(xe::path_to_utf8(path).c_str()), &xe_file_close);
  if (!file) {
    return X_STATUS_NO_SUCH_FILE;
  }
  XCONTENT_AGGREGATE_DATA read;
  if (!xe_file_read(file.get(), 0, &read, sizeof(read))) {
    return X_STATUS_END_OF_FILE;
  }
  data = read;
  return X_STATUS_SUCCESS;
}

X_RESULT ContentManager::CreatePackage(const uint64_t xuid,
                                       const XCONTENT_AGGREGATE_DATA& data) {
  auto global_lock = global_critical_region_.Acquire();
  if (!NameIsOneEntry(data.file_name())) {
    return X_ERROR_INVALID_NAME;
  }
  const auto package_path = ResolvePackagePath(xuid, data);
  std::error_code ec;
  if (std::filesystem::exists(package_path, ec)) {
    // Exists, must not!
    return X_ERROR_ALREADY_EXISTS;
  }
  if (!std::filesystem::create_directories(package_path, ec)) {
    return X_ERROR_ACCESS_DENIED;
  }
  WriteContentHeaderFile(xuid, data);
  return X_ERROR_SUCCESS;
}

X_RESULT ContentManager::TruncateContent(const uint64_t xuid,
                                         const XCONTENT_AGGREGATE_DATA& data) {
  auto global_lock = global_critical_region_.Acquire();
  if (!NameIsOneEntry(data.file_name())) {
    return X_ERROR_INVALID_NAME;
  }
  const auto package_path = ResolvePackagePath(xuid, data);
  if (IsContentOpen(package_path)) {
    return X_ERROR_SHARING_VIOLATION;
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(package_path, ec)) {
    // A container file: an empty directory in its place.
    return std::filesystem::remove(package_path, ec) &&
                   std::filesystem::create_directory(package_path, ec)
               ? X_ERROR_SUCCESS
               : X_ERROR_ACCESS_DENIED;
  }
  for (const auto& entry : xe::filesystem::ListFiles(package_path)) {
    if (entry.name == vfs::kPackageThumbnailFileName) {
      continue;
    }
    std::filesystem::remove_all(entry.path / entry.name, ec);
    if (ec) {
      return X_ERROR_ACCESS_DENIED;
    }
  }
  return X_ERROR_SUCCESS;
}

X_RESULT ContentManager::CreateContent(const std::string_view root_name,
                                       const uint64_t xuid,
                                       const XCONTENT_AGGREGATE_DATA& data) {
  auto global_lock = global_critical_region_.Acquire();

  if (!NameIsOneEntry(data.file_name())) {
    return X_ERROR_INVALID_NAME;
  }

  if (IsRootTaken(root_name)) {
    // Already content open with this root name.
    return X_ERROR_ALREADY_EXISTS;
  }

  if (const X_RESULT result = CreatePackage(xuid, data)) {
    return result;
  }

  auto package = ResolvePackage(root_name, xuid, data);
  if (!package) {
    return X_ERROR_ACCESS_DENIED;
  }

  if (!open_packages_.Push(package.get())) {
    return X_ERROR_NOT_ENOUGH_MEMORY;
  }
  package.release();

  return X_ERROR_SUCCESS;
}

X_RESULT ContentManager::OpenContent(const std::string_view root_name,
                                     const uint64_t xuid,
                                     const XCONTENT_AGGREGATE_DATA& data,
                                     uint32_t& content_license,
                                     const uint32_t disc_number) {
  auto global_lock = global_critical_region_.Acquire();

  if (!NameIsOneEntry(data.file_name())) {
    return X_ERROR_INVALID_NAME;
  }

  if (IsRootTaken(root_name)) {
    // Already content open with this root name.
    return X_ERROR_ALREADY_EXISTS;
  }

  auto package_path = ResolvePackagePath(xuid, data);
  if (!std::filesystem::exists(package_path)) {
    // Does not exist, must be created.
    return X_ERROR_FILE_NOT_FOUND;
  }

  // Open package.
  auto package = ResolvePackage(root_name, xuid, data, disc_number);
  if (!package) {
    return X_ERROR_FILE_NOT_FOUND;
  }

  package->LoadPackageLicenseMask(ResolvePackageHeaderPath(
      data.file_name(), xuid, data.title_id, data.content_type));

  content_license = package->GetPackageLicense();
  if (static_cast<uint32_t>(cvars::license_mask) > 0) {
    content_license |= cvars::license_mask;
  }

  // Check for SPA file in package. Check it only for DLCs
  if (data.content_type == XContentType::kMarketplaceContent) {
    std::string spa_path = fmt::format("{}:\\{}", root_name, kSpaFilename);
    auto spa_update = kernel_state_->file_system()->ResolvePath(spa_path);
    if (spa_update) {
      UpdateSpaData(spa_update);
    }
  }

  if (!open_packages_.Push(package.get())) {
    return X_ERROR_NOT_ENOUGH_MEMORY;
  }
  package.release();

  return X_ERROR_SUCCESS;
}

X_RESULT ContentManager::CloseContent(const std::string_view root_name) {
  auto global_lock = global_critical_region_.Acquire();

  // 415607D6 - Uses XamContentCreate with name "save", but XamContentClose with
  // "SAVE".
  const uint32_t index = FindOpenPackage(root_name);
  if (index == open_packages_.count()) {
    return X_ERROR_FILE_NOT_FOUND;
  }
  const std::unique_ptr<ContentPackage> package(open_packages_[index]);
  CloseOpenedFilesFromContent(*package);
  open_packages_.Remove(index);

  return X_ERROR_SUCCESS;
}

X_RESULT ContentManager::GetContentThumbnail(
    const uint64_t xuid, const XCONTENT_AGGREGATE_DATA& data, uint8_t* out,
    const uint32_t capacity, uint32_t* out_size) {
  auto global_lock = global_critical_region_.Acquire();

  *out_size = 0;
  if (!NameIsOneEntry(data.file_name())) {
    return X_ERROR_INVALID_NAME;
  }

  auto package_path = ResolvePackagePath(xuid, data);
  auto thumb_path = package_path / vfs::kPackageThumbnailFileName;
  std::error_code ec;
  const auto file_len = std::filesystem::file_size(thumb_path, ec);
  if (ec) {
    return std::filesystem::exists(package_path, ec) ? X_ERROR_FILE_NOT_FOUND
                                                     : X_ERROR_PATH_NOT_FOUND;
  }
  const uint32_t size =
      file_len > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(file_len);
  *out_size = size;
  if (!out) {
    // Only the size was asked for.
    return X_ERROR_SUCCESS;
  }
  if (capacity < size) {
    return X_ERROR_INSUFFICIENT_BUFFER;
  }
  auto file = xe::filesystem::OpenFile(thumb_path, "rb");
  if (!file) {
    *out_size = 0;
    return X_ERROR_FILE_NOT_FOUND;
  }
  // Read into the caller's memory, and as long as what was read: no bytes
  // that never came.
  *out_size = static_cast<uint32_t>(fread(out, 1, size, file));
  fclose(file);
  return X_ERROR_SUCCESS;
}

X_RESULT ContentManager::SetContentThumbnail(
    const uint64_t xuid, const XCONTENT_AGGREGATE_DATA& data,
    const uint8_t* bytes, const uint32_t size) {
  auto global_lock = global_critical_region_.Acquire();
  if (!NameIsOneEntry(data.file_name())) {
    return X_ERROR_INVALID_NAME;
  }
  // No more than a package's header has room for, and written from where
  // the caller has it.
  if (size > XE_CONTENT_THUMBNAIL_MAX || (size && !bytes)) {
    return X_ERROR_INVALID_PARAMETER;
  }
  auto package_path = ResolvePackagePath(xuid, data);
  std::error_code ec;
  if (std::filesystem::exists(package_path, ec)) {
    auto thumb_path = package_path / vfs::kPackageThumbnailFileName;
    auto file = xe::filesystem::OpenFile(thumb_path, "wb");
    if (!file) {
      return X_ERROR_ACCESS_DENIED;
    }
    const bool written = fwrite(bytes, 1, size, file) == size;
    fclose(file);
    return written ? X_ERROR_SUCCESS : X_ERROR_ACCESS_DENIED;
  } else {
    return X_ERROR_PATH_NOT_FOUND;
  }
}

X_RESULT ContentManager::DeleteContent(const uint64_t xuid,
                                       const XCONTENT_AGGREGATE_DATA& data) {
  auto global_lock = global_critical_region_.Acquire();

  // Everything under the path goes, so the path is one package's and
  // nothing else's.
  if (!NameIsOneEntry(data.file_name())) {
    return X_ERROR_INVALID_NAME;
  }

  const auto package_path = ResolvePackagePath(xuid, data);
  if (IsContentOpen(package_path)) {
    return X_ERROR_SHARING_VIOLATION;
  }
  std::error_code ec;
  const auto removed = std::filesystem::remove_all(package_path, ec);
  if (ec) {
    XELOGE("{}: Cannot delete {}: {}", __func__, package_path, ec.message());
    return X_ERROR_ACCESS_DENIED;
  }
  if (!removed) {
    return X_ERROR_PATH_NOT_FOUND;
  }
  // Its header, which would name another package of the name: at
  // title/Headers/type/name.header for title/type/name.
  const auto type_path = package_path.parent_path();
  std::filesystem::remove(type_path.parent_path() / kGameContentHeaderDirName /
                              type_path.filename() /
                              package_path.filename().concat(".header"),
                          ec);
  return X_ERROR_SUCCESS;
}

std::filesystem::path ContentManager::ResolveGameUserContentPath(
    const uint64_t xuid) {
  auto xuid_str = fmt::format("{:016X}", xuid);
  auto title_id = fmt::format("{:08X}", kernel_state_->title_id());

  return root_path_ / xuid_str / kDashboardStringID / "00010000" / xuid_str /
         title_id;
}

uint32_t ContentManager::FindOpenPackage(
    const std::string_view root_name) const {
  uint32_t index = 0;
  while (index < open_packages_.count() &&
         !xe::utf8::equal_case(open_packages_[index]->root_name(), root_name)) {
    ++index;
  }
  return index;
}

bool ContentManager::IsRootTaken(const std::string_view root_name) {
  auto global_lock = global_critical_region_.Acquire();
  return FindOpenPackage(root_name) != open_packages_.count() ||
         kernel_state_->file_system()->IsSymbolicLinkRegistered(
             std::string(root_name) + ':');
}

bool ContentManager::IsContentOpen(
    const std::filesystem::path& package_path) const {
  for (uint32_t i = 0; i < open_packages_.count(); ++i) {
    std::error_code ec;
    if (std::filesystem::equivalent(package_path,
                                    open_packages_[i]->package_path(), ec)) {
      return true;
    }
  }
  return false;
}

void ContentManager::CloseOpenedFilesFromContent(
    const ContentPackage& package) {
  // TODO(Gliniak): Cleanup this code to care only about handles
  // related to provided content
  const std::vector<object_ref<XFile>> all_files_handles =
      kernel_state_->object_table()->GetObjectsByType<XFile>(
          XObject::Type::File);

  for (const object_ref<XFile>& file : all_files_handles) {
    std::string file_path = file->entry()->absolute_path();
    bool is_file_inside_content =
        utf8::starts_with(file_path, package.device_path());

    if (is_file_inside_content) {
      file->ReleaseHandle();
    }
  }
}

uint64_t ContentManager::GetContentTotalSpace() const {
  std::error_code ec;
  const auto drive_stats = std::filesystem::space(root_path_, ec);
  if (ec) {
    XELOGW("{}: {} (:08X)", __func__, ec.message(), ec.value());
    return 0;
  }

  return drive_stats.capacity;
}

uint64_t ContentManager::GetContentFreeSpace() const {
  std::error_code ec;
  const auto drive_stats = std::filesystem::space(root_path_, ec);
  if (ec) {
    XELOGW("{}: {} (:08X)", __func__, ec.message(), ec.value());
    return 0;
  }

  return drive_stats.free;
}

bool ContentManager::UpdateSpaData(vfs::Entry* spa_file_update) {
  vfs::File* file;
  if (spa_file_update->Open(vfs::FileAccess::kFileReadData, &file) !=
      X_STATUS_SUCCESS) {
    return false;
  }

  const size_t size = spa_file_update->size();
  std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[size]);
  size_t read_bytes = 0;
  const X_STATUS read_status =
      data ? file->ReadSync({data.get(), size}, 0, &read_bytes)
           : X_STATUS_NO_MEMORY;
  file->Destroy();
  if (read_status != X_STATUS_SUCCESS) {
    return false;
  }

  kernel_state_->xam_state()->UpdateSpa({data.get(), read_bytes});
  return true;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
