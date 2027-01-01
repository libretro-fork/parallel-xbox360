/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2023 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <cerrno>

#if !defined(_WIN32)
#include <dlfcn.h>
#endif

#include "xenia/emulator.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include "third_party/fmt/include/fmt/format.h"
#include "xenia/apu/audio_system.h"
#include "xenia/base/assert.h"
#include "libretro/core_file_probe.h"
#include "libretro/core_clock.h"
#include "xenia/base/cvar.h"
#include "xenia/base/debugging.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/mapped_memory.h"
#include "xenia/base/memory.h"
#include "xenia/base/platform.h"
#include "xenia/base/string.h"
#include "xenia/base/utf8.h"
#include "xenia/cpu/backend/code_cache.h"
#include "xenia/cpu/backend/null_backend.h"
#include "xenia/cpu/cpu_flags.h"
#include "xenia/cpu/thread_state.h"
#include "xenia/gpu/command_processor.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/hid/input_driver.h"
#include "xenia/hid/input_system.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/title_id_utils.h"
#include "xenia/kernel/user_module.h"
#include "xenia/kernel/xam/xam_module.h"
#include "xenia/kernel/xam/xdbf/spa_info.h"
#include "xenia/kernel/xbdm/xbdm_module.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_module.h"
#include "xenia/kernel/xthread.h"
#include "xenia/memory.h"
#include "xenia/vfs/device.h"
#include "xenia/vfs/devices/disc_image_device.h"
#include "xenia/vfs/devices/disc_zarchive_device.h"
#include "xenia/vfs/devices/host_path_device.h"
#include "xenia/vfs/devices/null_device.h"
#include "xenia/vfs/devices/xcontent_container_device.h"
#include "xenia/vfs/entry.h"
#include "xenia/vfs/file.h"
#include "xenia/vfs/virtual_file_system.h"
#include "xenia/vfs/xbe_metadata.h"

#if XE_ARCH_AMD64
#include "xenia/cpu/backend/x64/x64_backend.h"
#elif XE_ARCH_ARM64
#include "xenia/cpu/backend/a64/a64_backend.h"
#endif  // XE_ARCH

DEFINE_string(
    launch_module, "",
    "Executable to launch from the .iso or the package instead of default.xex "
    "or the module specified by the game. Leave blank to launch the default "
    "module.",
    "General");

DEFINE_string(media_type, "auto",
              "Media the title is told it runs from. Use: [auto, hdd, odd]. "
              "auto matches the launched image - ODD for iso/zar, HDD for a "
              "directly launched default.xex, and STFS containers report "
              "their type based on whether they are disc or digital dumps. "
              "This should mostly be fine, but some disc dumps want to run "
              "as HDD to avoid unnecessary file installs, while others may "
              "need to run as ODD to force those installs.",
              "Content");

// SetupSubsystems and MountStandardDrives read these, so they live with the
// Emulator rather than in xenia_main.cc - the trace dumps, trace viewers and
// demos all host an Emulator without linking the app.
#if XE_PLATFORM_WIN32
#define APU_OPTIONS "[xaudio2, sdl, nop]"
#define GPU_OPTIONS "[d3d12, vulkan, null]"
DEFINE_string(apu, "xaudio2", "Audio system. Use: " APU_OPTIONS, "APU");
DEFINE_string(gpu, "d3d12", "Graphics system. Use: " GPU_OPTIONS, "GPU");
#elif XE_PLATFORM_MAC
#define APU_OPTIONS "[sdl, nop]"
#define GPU_OPTIONS "[metal, vulkan, null]"
DEFINE_string(apu, "sdl", "Audio system. Use: " APU_OPTIONS, "APU");
DEFINE_string(gpu, "metal", "Graphics system. Use: " GPU_OPTIONS, "GPU");
#else
#define APU_OPTIONS "[sdl, nop]"
#define GPU_OPTIONS "[vulkan, null]"
DEFINE_string(apu, "sdl", "Audio system. Use: " APU_OPTIONS, "APU");
DEFINE_string(gpu, "vulkan", "Graphics system. Use: " GPU_OPTIONS, "GPU");
#endif

DEFINE_bool(mount_scratch, false, "Enable scratch mount", "Storage");

DEFINE_bool(mount_cache, true, "Enable cache mount", "Storage");

DECLARE_int32(console_type);

namespace xe {

// The build of XeFu that runs original Xbox games.
static constexpr char kXeFuLauncher[] = "xbox.xex";

Emulator::Emulator(const xe::HostPath& command_line,
                   const xe::HostPath& storage_root,
                   const xe::HostPath& content_root,
                   const xe::HostPath& cache_root)
    : command_line_(command_line),
      storage_root_(storage_root),
      content_root_(content_root),
      cache_root_(cache_root),
      title_name_(),
      title_version_(),
      memory_(),
      audio_system_(),
      audio_media_player_(),
      graphics_system_(),
      input_system_(),
      export_resolver_(),
      file_system_(),
      kernel_state_(),
      main_thread_(),
      title_id_(std::nullopt) {
  xe_launch_state_init(&launch_state_);
}

Emulator::~Emulator() { Shutdown(); }

void Emulator::Shutdown() {
  XELOGI("Emulator::Shutdown: starting teardown");
  // Output waits must be cancellable before any dependent worker is joined.
  if (audio_system_) audio_system_->CancelPendingOutput();

  // Note that we delete things in the reverse order they were initialized.

  // Each step logged and flushed: a host that tears the emulator down
  // without exiting (the libretro core) can hang in one, and a buffered log
  // would not say which (NNshi)
  const auto step = [](const char* what) {
    XELOGI("Emulator::Shutdown: {}", what);
    xe::FlushLog();
  };

  // Give the systems time to shutdown before we delete them.
  if (graphics_system_) {
    step("graphics system");
    graphics_system_->Shutdown();
  }
  if (audio_system_) {
    step("audio system");
    audio_system_->Shutdown();
  }

  main_thread_ = nullptr;

  // Keep input_system_ alive across relaunch — it's bound to the persistent
  // window and SDL requires init/quit on the same thread.
  if (!is_relaunching()) {
    step("input system");
    input_system_.reset();
  }
  step("freeing graphics and audio");
  graphics_system_.reset();
  audio_media_player_.reset();
  audio_system_.reset();

  step("kernel");
  kernel_state_.reset();
  step("file system");
  file_system_.reset();
  patcher_.reset();

  step("processor and memory");
  processor_.reset();
  export_resolver_.reset();
  memory_.reset();

  xe_fault_uninstall(OnFaultThunk, this);

  title_id_ = std::nullopt;
  title_name_.clear();
  title_version_.clear();

  XELOGI("Emulator::Shutdown: teardown complete");
}

uint32_t Emulator::main_thread_id() {
  return main_thread_ ? main_thread_->thread_id() : 0;
}

X_STATUS Emulator::Setup(bool require_cpu_backend,
                         AudioSystemFactory audio_system_factory,
                         GraphicsSystemFactory graphics_system_factory,
                         InputDriverFactory input_driver_factory) {
  // Store parameters for reuse across Shutdown/Setup cycles.
  // Only overwrite if non-null so re-calls after Shutdown keep prior values.

  require_cpu_backend_ = require_cpu_backend;
  if (audio_system_factory) {
    audio_system_factory_ = audio_system_factory;
  }
  if (graphics_system_factory) {
    graphics_system_factory_ = graphics_system_factory;
  }
  if (input_driver_factory) {
    input_driver_factory_ = input_driver_factory;
  }

  // The guest's time starts here.
  xe_guest_clock_start(xe_clock_system_time());

  XELOGI("{}: Initializing Memory...", __func__);
  // Create memory system first, as it is required for other systems.
  memory_ = std::make_unique<Memory>();
  if (!memory_->Initialize()) {
    XELOGE("{}: Cannot initalize memory!", __func__);
    return X_STATUS_UNSUCCESSFUL;
  }

  XELOGI("{}: Initializing Exports...", __func__);
  // Shared export resolver used to attach and query for HLE exports.
  export_resolver_ = std::make_unique<xe::cpu::ExportResolver>();

  std::unique_ptr<xe::cpu::backend::Backend> backend;
#if XE_ARCH_AMD64
  if (cvars::cpu == "x64") {
    backend.reset(new xe::cpu::backend::x64::X64Backend());
  }
#elif XE_ARCH_ARM64
  if (cvars::cpu == "a64") {
    backend.reset(new xe::cpu::backend::a64::A64Backend());
  }
#endif  // XE_ARCH
  if (cvars::cpu == "any") {
    if (!backend) {
#if XE_ARCH_AMD64
      backend.reset(new xe::cpu::backend::x64::X64Backend());
#elif XE_ARCH_ARM64
      backend.reset(new xe::cpu::backend::a64::A64Backend());
#endif  // XE_ARCH
    }
  }
  if (!backend && !require_cpu_backend_) {
    backend.reset(new xe::cpu::backend::NullBackend());
  }

  XELOGI("{}: Initializing Processor...", __func__);
  // Initialize the CPU.
  processor_ = std::make_unique<xe::cpu::Processor>(memory_.get(),
                                                    export_resolver_.get());
  if (!processor_->Setup(std::move(backend))) {
    XELOGE("{}: Cannot initalize processor!", __func__);
    return X_STATUS_UNSUCCESSFUL;
  }

  // Input system persists across relaunch — SDL requires init/quit on the
  // same thread, so drivers are attached here on the emulator thread.
  if (!input_system_) {
    XELOGI("{}: Initializing HID...", __func__);
    input_system_ = std::make_unique<xe::hid::InputSystem>();
    if (!input_system_) {
      XELOGE("{}: Cannot initalize input_system!", __func__);
      return X_STATUS_NOT_IMPLEMENTED;
    }
    if (input_driver_factory_) {
      auto input_driver = input_driver_factory_();
      if (input_driver) input_system_->AddDriver(std::move(input_driver));
    }
    if (const X_STATUS result = input_system_->Setup(); result) {
      return result;
    }
  }



  XELOGI("{}: Initializing VFS...", __func__);
  // Bring up the virtual filesystem used by the kernel.
  file_system_ = std::make_unique<xe::vfs::VirtualFileSystem>();

  patcher_ = std::make_unique<xe::patcher::Patcher>(storage_root_ / "patches");

  XELOGI("{}: Initializing Kernel...", __func__);
  // Shared kernel state.
  kernel_state_ = std::make_unique<xe::kernel::KernelState>(this);
#define LOAD_KERNEL_MODULE(t) \
  static_cast<void>(kernel_state_->LoadKernelModule<kernel::t>())
  // HLE kernel modules.
  LOAD_KERNEL_MODULE(xboxkrnl::XboxkrnlModule);
  LOAD_KERNEL_MODULE(xam::XamModule);

  // 415608C3 anti-cheat checks if XDBM is loaded.
  if (cvars::console_type >= 0) {
    LOAD_KERNEL_MODULE(xbdm::XbdmModule);
  }
#undef LOAD_KERNEL_MODULE

  xe_fault_install(OnFaultThunk, this);

  return X_STATUS_SUCCESS;
}

X_STATUS Emulator::SetupSubsystems() {
  X_STATUS result = X_STATUS_SUCCESS;

  if (audio_system_factory_ && !audio_system_) {
    XELOGI("{}: Initializing Audio...", __func__);
    audio_system_ = audio_system_factory_(processor_.get());
    if (!audio_system_) {
      XELOGE("{}: Cannot initalize audio_system!", __func__);
      return X_STATUS_NOT_IMPLEMENTED;
    }
  }

  if (graphics_system_factory_ && !graphics_system_) {
    XELOGI("{}: Initializing Graphics...", __func__);
    graphics_system_ = graphics_system_factory_();
    if (!graphics_system_) {
      XELOGE("{}: Cannot initalize graphics_system!", __func__);
      return X_STATUS_NOT_IMPLEMENTED;
    }
  }

  if (graphics_system_) {
    XELOGI("{}: Starting graphics_system...", __func__);
    // Guest output capture is required for the frontend frame handoff.
    result = graphics_system_->Setup(
        processor_.get(), kernel_state_.get(),
        true);
    if (result) {
      XELOGE("{}: Failed to setup graphics_system!", __func__);
      return result;
    }
  }

  if (audio_system_) {
    XELOGI("{}: Starting audio_system...", __func__);
    result = audio_system_->Setup(kernel_state_.get());
    if (result) {
      XELOGE("{}: Failed to setup audio_system!", __func__);
      return result;
    }
    audio_media_player_ = std::make_unique<apu::AudioMediaPlayer>(
        audio_system_.get(), kernel_state_.get());
    audio_media_player_->Setup();
  }

  active_gpu_backend_ = cvars::gpu;
  active_apu_backend_ = cvars::apu;
  return result;
}

void Emulator::ShutdownSubsystems() {
  // Dependents first: media player holds audio_system_, presenter holds the
  // graphics_system_ provider.
  if (audio_system_) audio_system_->CancelPendingOutput();
  audio_media_player_.reset();
  if (audio_system_) {
    audio_system_->Shutdown();
    audio_system_.reset();
  }
  if (graphics_system_) {
    graphics_system_->Shutdown();
    graphics_system_.reset();
  }
}

X_STATUS Emulator::TerminateTitle() {
  if (!is_title_open()) {
    return X_STATUS_UNSUCCESSFUL;
  }

  kernel_state_->TerminateTitle();
  title_id_ = std::nullopt;
  title_name_ = "";
  title_version_ = "";
  return X_STATUS_SUCCESS;
}

const std::unique_ptr<vfs::Device> Emulator::CreateVfsDevice(
    const xe::HostPath& path, const std::string_view mount_path) {
  std::unique_ptr<vfs::Device> device;
  // Must check if the type has changed e.g. XamSwapDisc
  switch (GetFileSignature(path)) {
    case FileSignatureType::XEX0:
    case FileSignatureType::XEXQ:
    case FileSignatureType::XEXH:
    case FileSignatureType::XEX25:
    case FileSignatureType::XEX1:
    case FileSignatureType::XEX2:
    case FileSignatureType::ELF:
    case FileSignatureType::XBE: {
      device = std::make_unique<vfs::HostPathDevice>(mount_path, path.parent(),
                                                     true);
    } break;
    case FileSignatureType::LIVE:
    case FileSignatureType::CON:
    case FileSignatureType::PIRS: {
      device =
          vfs::XContentContainerDevice::CreateContentDevice(mount_path, path);
    } break;
    case FileSignatureType::XISO: {
      device = std::make_unique<vfs::DiscImageDevice>(mount_path, path);
    } break;
    case FileSignatureType::ZAR: {
      device = std::make_unique<vfs::DiscZarchiveDevice>(mount_path, path);
    } break;
    case FileSignatureType::EXE:
    case FileSignatureType::Unknown:
    default:
      return nullptr;
      break;
  }

  // The launched title's own storage, and the only mount given request timing,
  // since nothing streams content through the save, profile or cache mounts.
  if (device) {
    device->drive_timing().Configure();
  }
  return device;
}

X_STATUS Emulator::MountPath(const xe::HostPath& path,
                             const std::string_view mount_path) {
  auto device = CreateVfsDevice(path, mount_path);
  if (!device || !device->Initialize()) {
    XELOGE(
        "Unable to mount the selected file, it is an unsupported format or "
        "corrupted.");
    return X_STATUS_NO_SUCH_FILE;
  }
  if (!file_system_->RegisterDevice(std::move(device))) {
    XELOGE("Unable to register the input file to {}.", mount_path);
    return X_STATUS_NO_SUCH_FILE;
  }

  file_system_->UnregisterSymbolicLink(kDefaultPartitionSymbolicLink);
  file_system_->UnregisterSymbolicLink(kDefaultGameSymbolicLink);
  file_system_->UnregisterSymbolicLink("plugins:");

  // Create symlinks to the device.
  file_system_->RegisterSymbolicLink(kDefaultGameSymbolicLink, mount_path);
  file_system_->RegisterSymbolicLink(kDefaultPartitionSymbolicLink, mount_path);
  kernel_state_->title_mount_path_ = mount_path;

  return X_STATUS_SUCCESS;
}

Emulator::FileSignatureType Emulator::GetFileSignature(
    const xe::HostPath& path) {
  struct ProbeOwner {
    xe_file_probe probe = {};
    ~ProbeOwner() { xe_file_probe_close(&probe); }
  } owner;
  const std::string& utf8_path = path.str();
  if (!xe_file_probe_open(&owner.probe, utf8_path.c_str())) {
    XELOGE("{}: cannot read signature from {}", __func__, utf8_path);
    return FileSignatureType::Unknown;
  }
  const unsigned char* file_magic = owner.probe.head;
  fourcc_t magic_value =
      make_fourcc(file_magic[0], file_magic[1], file_magic[2], file_magic[3]);

  switch (magic_value) {
    case xe::cpu::kXEX0Signature:
      return FileSignatureType::XEX0;
    case xe::cpu::kXEXQSignature:
      return FileSignatureType::XEXQ;
    case xe::cpu::kXEXHSignature:
      return FileSignatureType::XEXH;
    case xe::cpu::kXEX25Signature:
      return FileSignatureType::XEX25;
    case xe::cpu::kXEX1Signature:
      return FileSignatureType::XEX1;
    case xe::cpu::kXEX2Signature:
      return FileSignatureType::XEX2;
    case xe::vfs::kCONSignature:
      return FileSignatureType::CON;
    case xe::vfs::kLIVESignature:
      return FileSignatureType::LIVE;
    case xe::vfs::kPIRSSignature:
      return FileSignatureType::PIRS;
    case xe::vfs::kXSFSignature:
      return FileSignatureType::XISO;
    case xe::cpu::kXBESignature:
      return FileSignatureType::XBE;
    case xe::cpu::kElfSignature:
      return FileSignatureType::ELF;
    default:
      break;
  }

  magic_value = make_fourcc(file_magic[0], file_magic[1], 0, 0);

  if (xe::kernel::kEXESignature == magic_value) {
    return FileSignatureType::EXE;
  }

  unsigned char tail[4];
  if (!xe_file_probe_tail(&owner.probe, tail)) {
    XELOGE("{}: cannot read archive footer from {}", __func__, utf8_path);
    return FileSignatureType::Unknown;
  }
  magic_value = make_fourcc(tail[0], tail[1], tail[2], tail[3]);

  if (xe::vfs::kZarMagic == magic_value) {
    return FileSignatureType::ZAR;
  }

  xe_file_probe_close(&owner.probe);

  // By its volume descriptor alone. Its directories are read when it is
  // mounted.
  if (vfs::DiscImageDevice::IsDiscImage(path)) {
    return FileSignatureType::XISO;
  }

  XELOGE("{}: {} ({:08X})", __func__, path.extension(), magic_value);
  return FileSignatureType::Unknown;
}

// Whether a disc image holds an original Xbox game rather than an Xbox 360
// one, from the executables in its root.
static bool IsXboxOriginalDisc(const xe::HostPath& path) {
  auto mmap = xe::MappedMemory::Open(path, xe::MappedMemory::Mode::kRead);
  return mmap &&
         vfs::FindXboxOriginalXbe(mmap->data(), mmap->size()).has_value();
}

X_STATUS Emulator::LaunchPath(const xe::HostPath& path) {
  // A relaunch must not tear down what this mounts into and loads from.
  std::lock_guard<std::recursive_mutex> launch_lock(launch_mutex_);
  // Remember for relaunch fallback
  if (!path.empty()) {
    last_launch_path_ = path;
  }
  if (!KeepsXboxGame(path)) {
    EjectXboxGame();
  }
  // A file an earlier launch missed says nothing about this one.
  missing_xefu_file_.clear();

  X_STATUS mount_result = X_STATUS_SUCCESS;

  switch (GetFileSignature(path)) {
    case FileSignatureType::XEX0:
    case FileSignatureType::XEXQ:
    case FileSignatureType::XEXH:
    case FileSignatureType::XEX25:
    case FileSignatureType::XEX1:
    case FileSignatureType::XEX2:
    case FileSignatureType::ELF: {
      mount_result = MountPath(path, "\\Device\\Package_0");
      return mount_result ? mount_result : LaunchXexFile(path);
    } break;
    case FileSignatureType::LIVE:
    case FileSignatureType::CON:
    case FileSignatureType::PIRS: {
      auto header = vfs::XContentContainerDevice::ReadContainerHeader(path);
      if (header && header->content_metadata.content_type.get() ==
                        XContentType::kXboxTitle) {
        return LaunchXboxOriginal(path, "default.xbe");
      }
      mount_result = MountPath(path, "\\Device\\Package_0");
      return mount_result ? mount_result : LaunchStfsContainer(path);
    } break;
    case FileSignatureType::XISO: {
      if (IsXboxOriginalDisc(path)) {
        return LaunchXboxOriginal(path, "default.xbe");
      }
      mount_result = MountPath(path, "\\Device\\Cdrom0");
      return mount_result ? mount_result : LaunchDiscImage(path);
    } break;
    case FileSignatureType::XBE: {
      return LaunchXboxOriginal(path, std::string(path.name()));
    } break;
    case FileSignatureType::ZAR: {
      mount_result = MountPath(path, "\\Device\\Cdrom0");
      return mount_result ? mount_result : LaunchDiscImage(path);
    } break;
    case FileSignatureType::EXE:
    case FileSignatureType::Unknown:
    default:
      return X_STATUS_NOT_SUPPORTED;
      break;
  }
}

void Emulator::SetDeploymentType(XDeploymentType detected_type) {
  XDeploymentType type = detected_type;
  if (cvars::media_type == "hdd") {
    // kDownload is already an HDD device, and says more about the title.
    if (detected_type != XDeploymentType::kDownload) {
      type = XDeploymentType::kInstalledToHDD;
    }
  } else if (cvars::media_type == "odd") {
    type = XDeploymentType::kOpticalDisc;
  } else if (cvars::media_type != "auto") {
    XELOGW("Unknown media_type '{}', using auto", cvars::media_type);
  }

  if (type != detected_type) {
    XELOGI("Deployment type overridden to {}", cvars::media_type);
  }
  kernel_state_->deployment_type_ = type;
}

X_STATUS Emulator::LaunchXexFile(const xe::HostPath& path) {
  // We create a virtual filesystem pointing to its directory and symlink
  // that to the game filesystem.
  // e.g., /my/files/foo.xex will get a local fs at:
  // \\Device\\Package_0
  // and then get that symlinked to game:\, so
  // -> game:\foo.xex
  // Launch the game.
  auto fs_path =
      fmt::format("{}\\", kDefaultGameSymbolicLink) + std::string(path.name());
  X_STATUS result = CompleteLaunch(path, fs_path);

  if (XFAILED(result)) {
    return result;
  }

  SetDeploymentType(XDeploymentType::kInstalledToHDD);

  if (!kernel::IsSystemTitle(kernel_state_->title_id())) {
    return result;
  }

  const std::string mount_path =
      utf8::find_base_guest_path(kernel_state_->GetExecutableModule()->path());

  // System related symlinks. This should point to dashboard location in the
  // future.
  file_system_->RegisterSymbolicLink("\\SystemRoot", mount_path);

  auto module = kernel_state_->LoadUserModule("xam.xex");

  if (!module) {
    module = kernel_state_->LoadUserModule("$flash_xam.xex");
  }

  // The title is running by now, so a failure here doesn't fail the launch.
  if (module) {
    const X_STATUS xam_result =
        kernel_state_->FinishLoadingUserModule(module, false);
    if (XFAILED(xam_result)) {
      XELOGE("Failed to load the system xam module: {:08X}", xam_result);
    }
  }

  return X_STATUS_SUCCESS;
}

X_STATUS Emulator::LaunchDiscImage(const xe::HostPath& path) {
  std::string module_path = FindLaunchModule();
  X_STATUS result = CompleteLaunch(path, module_path);

  if (result == X_STATUS_NOT_FOUND && !cvars::launch_module.empty()) {
    return LaunchDefaultModule(path);
  }
  SetDeploymentType(XDeploymentType::kOpticalDisc);
  return result;
}

xe::HostPath Emulator::xefu_path() const { return storage_root_ / "xefu"; }

void Emulator::InsertXboxGame(const xe::HostPath& path) {
  xbox_disc_path_ = path;
  xbox_game_ = vfs::ExtractXbeMetadata(path);
}

bool Emulator::KeepsXboxGame(const xe::HostPath& path) const {
  // XeFu launches from its own folder.
  return path.parent().IsSame(xefu_path());
}

X_STATUS Emulator::LaunchXboxOriginal(const xe::HostPath& path,
                                      std::string_view xbe_name) {
  // As on the console, xbox.xex picks the XeFu build for the game and launches
  // it with the game's path, unless a XeFu build is set to run every game.
  const xe::HostPath launcher = xefu_path() / kXeFuLauncher;
  if (!launcher.IsFile()) {
    XELOGE("Original Xbox games run through XeFu, which needs {} in {}",
           kXeFuLauncher, xefu_path().str());
    // Somewhere for the user to copy XeFu to.
    xefu_path().MakeDirectory();
    ReportMissingXeFuFile(kXeFuLauncher);
    return X_STATUS_NOT_SUPPORTED;
  }
  // The dashboard starts xbox.xex with launch data that names the game, at the
  // offset XeFu reads it from too. Its first word is 0 from the dashboard and
  // 1 from xbox.xex starting XeFu.
  const uint32_t launched_by = 0;
  constexpr size_t kLaunchDataSize =
      kernel::xam::XamModule::LoaderData::kMaxLaunchDataSize;
  constexpr size_t kLaunchDataPathOffset = 0x1FC;
  const std::string xbe_path = "\\Device\\Cdrom0\\" + std::string(xbe_name);
  if (xbe_path.size() >= kLaunchDataSize - kLaunchDataPathOffset) {
    XELOGE("The original Xbox game's file name is too long: {}", xbe_name);
    return X_STATUS_INVALID_PARAMETER;
  }
  auto xam = kernel_state_->GetKernelModule<kernel::xam::XamModule>("xam.xex");
  if (!xam) {
    return X_STATUS_UNSUCCESSFUL;
  }
  auto& loader_data = xam->loader_data();
  loader_data.launch_data.assign(kLaunchDataSize, 0);
  xe::store_and_swap<uint32_t>(loader_data.launch_data.data(), launched_by);
  std::memcpy(loader_data.launch_data.data() + kLaunchDataPathOffset,
              xbe_path.data(), xbe_path.size());
  loader_data.launch_data_present = true;

  InsertXboxGame(path);
  X_STATUS result = MountPath(launcher, "\\Device\\Package_0");
  return result ? result : LaunchXexFile(launcher);
}

X_STATUS Emulator::LaunchStfsContainer(const xe::HostPath& path) {
  std::string module_path = FindLaunchModule();
  X_STATUS result = CompleteLaunch(path, module_path);

  if (result == X_STATUS_NOT_FOUND && !cvars::launch_module.empty()) {
    return LaunchDefaultModule(path);
  }

  auto* container = dynamic_cast<vfs::XContentContainerDevice*>(
      file_system_->GetDevice("\\Device\\Package_0"));
  const uint32_t content_type = container ? container->content_type() : 0;
  // A disc rip installed to the HDD still runs as a disc title.
  const bool is_disc_content =
      content_type == static_cast<uint32_t>(XContentType::kInstalledGame);
  SetDeploymentType(is_disc_content ? XDeploymentType::kOpticalDisc
                                    : XDeploymentType::kDownload);
  XELOGI("LaunchStfsContainer: content type {:08X}, running as {}",
         content_type, is_disc_content ? "optical disc" : "download");
  return result;
}

X_STATUS Emulator::LaunchDefaultModule(const xe::HostPath& path) {
  cvars::launch_module = "";
  std::string module_path = FindLaunchModule();
  X_STATUS result = CompleteLaunch(path, module_path);

  if (XSUCCEEDED(result)) {
    // No media info on this path, so assume a disc unless it's a system title.
    SetDeploymentType(kernel::IsSystemTitle(kernel_state_->title_id())
                          ? XDeploymentType::kInstalledToHDD
                          : XDeploymentType::kOpticalDisc);
  }
  return result;
}

void Emulator::RelaunchTitle(const std::string& host_path,
                             const std::string& launch_module,
                             uint32_t launch_flags,
                             std::vector<uint8_t> launch_data,
                             bool keep_xbox_game) {
  // Each UI launch and guest launch request relaunches on its own thread, so a
  // burst of them queues here. One a newer request replaced while it waited is
  // dropped.
  const uint64_t request = xe_launch_state_request(&launch_state_);
  std::lock_guard<std::recursive_mutex> launch_lock(launch_mutex_);
  if (request != xe_launch_state_latest(&launch_state_)) {
    XELOGI("RelaunchTitle: skipping {}, a newer request replaces it",
           host_path);
    return;
  }
  XELOGI(
      "RelaunchTitle: starting full in-process relaunch, target={}, module={}",
      host_path, launch_module);

  // Publish relaunch ownership before teardown so concurrent control sees it.
  xe_launch_state_set_active(&launch_state_, 1);
  StopTitleThreads();

  // Reports the relaunch failed, unless a newer request replaces it and starts
  // over itself. ResetTitle or that request clears the relaunch flag.
  auto fail = [this, request]() {
    if (request == xe_launch_state_latest(&launch_state_)) {
      ResetTitle();
    }
  };

  Shutdown();
  // After Shutdown() closes the title, which reads the game while it's open.
  if (!keep_xbox_game) {
    EjectXboxGame();
  }
  if (!SetupAgain()) {
    return;
  }
  if (const X_STATUS result = SetupSubsystems(); XFAILED(result)) {
    XELOGE("RelaunchTitle: setting up subsystems failed: {:08X}", result);
    fail();
    return;
  }

  // Populate launch data on the fresh xam module.
  auto xam_new =
      kernel_state_->GetKernelModule<kernel::xam::XamModule>("xam.xex");
  if (xam_new) {
    auto& ld = xam_new->loader_data();
    ld.host_path = host_path.empty() ? command_line_.str() : host_path;
    ld.launch_flags = launch_flags;
    ld.launch_data = std::move(launch_data);
    ld.launch_data_present = !ld.launch_data.empty();
  }

  // CompleteLaunch reads this cvar to determine the executable module.
  cvars::launch_module = launch_module;

  // Fall back to the initial launch path if host_path is empty (command-line
  // launch rather than loader_data-driven).
  auto launch_target =
      host_path.empty() ? last_launch_path_ : xe::HostPath(host_path);
  XELOGI("RelaunchTitle: launching '{}'", launch_target.str());
  if (const X_STATUS result = LaunchPath(launch_target); XFAILED(result)) {
    XELOGE("RelaunchTitle: launching '{}' failed: {:08X}", launch_target.str(),
           result);
    fail();
    return;
  }

  xe_launch_state_set_active(&launch_state_, 0);
  XELOGI("RelaunchTitle: relaunch complete");
}

void Emulator::StopTitleThreads() {
  if (audio_system_) audio_system_->CancelPendingOutput();
  // Each step logged and flushed, as in Shutdown: a teardown that hangs
  // leaves nothing else to tell which step it hung in (NNshi's Vulkan unload).
  const auto step = [](const char* what) {
    XELOGI("StopTitleThreads: {}", what);
    xe::FlushLog();
  };
  step("dispatch thread");
  kernel_state_->ShutdownDispatchThread();

  // Stop the GPU command processor before terminating guest threads so its
  // worker can cleanly run ShutdownContext and free its Vulkan resources.
  step("GPU command processor");
  if (graphics_system_ && graphics_system_->command_processor()) {
    graphics_system_->command_processor()->Shutdown();
  }
  // The other host workers too, as they're not terminated below.
  step("vblank worker");
  if (graphics_system_) {
    graphics_system_->StopVblankWorker();
  }
  step("audio worker");
  if (audio_system_) {
    audio_system_->StopWorker();
  }

  // Stop the dispatch thread before tearing down guest threads. Their fibers
  // run on it, so terminating one from this host thread while the dispatcher is
  // executing it would free the fiber out from under it. No-op if the scheduler
  // never started.
  step("guest scheduler");
  kernel_state_->guest_scheduler()->Shutdown();

  {
    auto threads =
        kernel_state()->object_table()->GetObjectsByType<kernel::XThread>(
            kernel::XObject::Type::Thread);
    XELOGI("StopTitleThreads: terminating {} threads", threads.size());
    for (auto thread : threads) {
      // Their owners stop host threads. Killing one could leave a lock it
      // holds taken for good.
      if (thread->is_host_thread()) {
        continue;
      }
      thread->Terminate(0);
    }
  }
  step("done");
}

void Emulator::ResetTitle() {
  // Drops relaunches requested before the reset.
  xe_launch_state_request(&launch_state_);
  std::lock_guard<std::recursive_mutex> launch_lock(launch_mutex_);
  XELOGI("ResetTitle: stopping title and resetting kernel");

  xe_launch_state_set_active(&launch_state_, 1);

  StopTitleThreads();

  Shutdown();
  // Nothing is left in the drive for the next launch.
  EjectXboxGame();
  SetupAgain();

  xe_launch_state_set_active(&launch_state_, 0);
  XELOGI("ResetTitle: complete");
}

void Emulator::MountStandardDrives() {
  static constexpr struct {
    const char* mount_path;
    const char* directory;
    const char* link;
  } kDrives[] = {
      {"\\SCRATCH", "scratch", "scratch:"},
      {"\\CACHE0", "cache0", "cache0:"},
      {"\\CACHE1", "cache1", "cache1:"},
      // Some (older?) games try accessing cache:\ too
      {"\\CACHE", "cache", "cache:"},
  };
  for (size_t i = 0; i < xe::countof(kDrives); ++i) {
    const auto& drive = kDrives[i];
    if (i ? !cvars::mount_cache : !cvars::mount_scratch) {
      continue;
    }
    auto device = std::make_unique<xe::vfs::HostPathDevice>(
        drive.mount_path, storage_root_ / drive.directory, false);
    if (!device->Initialize() ||
        !file_system_->RegisterDevice(std::move(device))) {
      XELOGE("Unable to mount {}", drive.link);
      continue;
    }
    file_system_->RegisterSymbolicLink(drive.link, drive.mount_path);
  }
}

namespace {
struct DiscAnswerContext {
  xe::HostPath* path;
  xe::threading::Fence* fence;
};
void DiscAnswer(void* opaque, const char* chosen) noexcept {
  DiscAnswerContext* context = static_cast<DiscAnswerContext*>(opaque);
  // The legacy emulator API still owns a native path. Never unwind through C
  // completion or strand this (or another) guest on a failed path conversion.
  try {
    *context->path = xe::HostPath(chosen);
  } catch (...) {
    context->path->clear();
  }
  context->fence->Signal();
}
}  // namespace

const xe::HostPath Emulator::GetNewDiscPath(std::string window_message,
                                            uint8_t disc_number) {
  xe::HostPath path;
  if (disc_request_) {
    xe::threading::Fence fence;
    DiscAnswerContext context = {&path, &fence};
    xe_disc_request request;
    xe_disc_request_init(&request, DiscAnswer, &context);
    disc_request_(disc_number, window_message.c_str(), &request);
    kernel::GuestScheduler::WaitOnFence(fence);
  }
  return path;
}
int Emulator::OnFaultThunk(xe_host_fault* fault, void* data) {
  return reinterpret_cast<Emulator*>(data)->OnFault(fault);
}

// VEH-resume target for a crashed fiber. We can't yield from inside the
// vectored exception handler, so we tell the OS to resume here, then the fiber
// detaches from the scheduler and yields forever. Other fibers keep running,
// only the crashed one is parked.
[[noreturn]] static void HaltCrashedFiberThunk() {
  auto* self = kernel::XThread::GetCurrentFiberThread();
  if (self) {
    self->guest_object<kernel::X_KTHREAD>()->thread_state =
        kernel::KTHREAD_STATE_TERMINATED;
    // The crash may have landed inside a wait poll, which never unwinds, and a
    // dead entry gates every other cooperative waiter on that object.
    kernel::XObject::AbandonCooperativeWait(self);
    auto* scheduler = self->kernel_state()->guest_scheduler();
    scheduler->ForgetCurrentThread();
    while (true) {
      scheduler->YieldToScheduler();  // never returns
    }
  }
  // Defend against a missing TLS or scheduler, should never happen.
  while (true) {
    xe::threading::NanoSleep(int64_t(1'000'000'000));  // 1 second
  }
}

// Parks a guest thread that faults during an in-process relaunch off the freed
// code; teardown's pending cancel exits it at this NanoSleep.
[[noreturn]] static void HaltDuringRelaunchThunk() {
  while (true) {
    xe::threading::NanoSleep(int64_t(1'000'000'000));
  }
}

// What a load or a store does, for the log.
static const char* FaultAccessName(const xe_host_fault* fault) {
  return fault->access == XE_FAULT_READS    ? "read"
         : fault->access == XE_FAULT_WRITES ? "write"
                                            : "unknown";
}

bool Emulator::OnFault(xe_host_fault* fault) {
  // In-process relaunch/reset frees state under still-running guest threads;
  // their faults are expected, so park them instead of crashing. The teardown
  // thread isn't a guest thread, so its own faults still surface.
  if (is_relaunching() && kernel::XThread::IsInThread()) {
    xe_fault_divert(fault, &HaltDuringRelaunchThunk);
    return true;
  }

  // Check to see if the exception occurred in guest code.
  auto code_cache = processor()->backend()->code_cache();
  auto code_base = code_cache->execute_base_address();
  auto code_end = code_base + code_cache->total_size();

  if (debugging::IsDebuggerAttached()) {
    // The host's debugger takes it.
    return false;
  }

  const uint64_t pc = xe_fault_pc(fault);
  if (!(pc >= code_base && pc < code_end)) {
    if (fault->kind == XE_FAULT_ACCESS &&
        xe::threading::Fiber::IsStackOverflowFault(
            reinterpret_cast<const void*>(fault->address))) {
      XELOGE("Fiber stack overflow: fault at {:X}", fault->address);
    }
    // Not in JIT'd guest code. In host-thread mode let the OS default handler
    // deal with it. In fiber mode the faulting thread is the shared dispatch
    // loop, so if a fiber is current halt just that fiber to keep the
    // dispatcher and the other fibers alive.
    if (auto* fiber_self = kernel::XThread::GetCurrentFiberThread()) {
      // ASLR moves the absolute PC each run, so log a stable module offset that
      // resolves against the pdb with "ln xenia_edge+<offset>". The module is
      // the one the PC is in: in a libretro core that is the core's library,
      // not the frontend's executable.
      uint64_t module_base = 0;
      // Nothing here takes memory from the heap, which the crash may have been
      // in.
      const char* module_name = "module";
#if XE_PLATFORM_WIN32 == 1
      char module_path[MAX_PATH] = {};
      HMODULE module_handle = nullptr;
      if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                 GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             reinterpret_cast<LPCWSTR>(pc), &module_handle)) {
        module_base = reinterpret_cast<uint64_t>(module_handle);
        if (GetModuleFileNameA(module_handle, module_path, MAX_PATH)) {
          const char* slash = std::strrchr(module_path, '\\');
          module_name = slash ? slash + 1 : module_path;
        }
      }
#else
      Dl_info dl_info;
      if (dladdr(reinterpret_cast<void*>(pc), &dl_info) && dl_info.dli_fbase) {
        module_base = reinterpret_cast<uint64_t>(dl_info.dli_fbase);
        if (dl_info.dli_fname) {
          const char* slash = std::strrchr(dl_info.dli_fname, '/');
          module_name = slash ? slash + 1 : dl_info.dli_fname;
        }
      }
#endif
      uint64_t module_offset =
          (module_base && pc >= module_base) ? pc - module_base : 0;
      // lr names the guest caller that entered the shim.
      uint32_t guest_lr =
          fiber_self->thread_state()
              ? uint32_t(fiber_self->thread_state()->context()->lr)
              : 0;
      // A #GP from a misaligned aligned-move arrives as an access violation
      // reporting address -1, so the stack pointer and its alignment are what
      // separate that from a real fault.
      const uint64_t host_sp = xe_fault_register(fault, XE_FAULT_STACK_POINTER);
      const char* code_name = "illegal instruction";
      char fault_detail[48] = "";
      if (fault->kind == XE_FAULT_ACCESS) {
        code_name = "access violation";
        std::snprintf(fault_detail, sizeof(fault_detail),
                      " (%s at 0x%016" PRIX64 ")", FaultAccessName(fault),
                      fault->address);
      }
      XELOGE(
          "Host-side crash on fiber thread (handle 0x{:08X}, guest tid "
          "0x{:08X}): {}{} at host PC 0x{:016X} ({}+0x{:X}, guest lr "
          "0x{:08X}, host sp 0x{:016X}, sp%16={}). "
          "Halting fiber to keep the dispatcher alive.",
          fiber_self->handle(), fiber_self->thread_id(), code_name,
          static_cast<const char*>(fault_detail), pc, module_name,
          module_offset, guest_lr, host_sp, host_sp % 16);
      xe_fault_divert(fault, &HaltCrashedFiberThunk);
      return true;
    }
    return false;
  }

  // Log and halt the faulting guest thread. Do not enter a blocking global
  // pause protocol from an exception callback; the frontend must stay usable.

  // Dump information into the log.
  auto current_thread = kernel::XThread::GetCurrentThread();
  assert_not_null(current_thread);

  auto guest_function = code_cache->LookupFunction(pc);

  auto context = current_thread->thread_state()->context();

  // A line at a time, for nothing here takes memory from the heap, which the
  // crash may have been in.
  XELOGE("==== CRASH DUMP ====");
  // Fiber-backed guest threads have no host thread, so report 0 for the host id
  // and avoid null-dereferencing thread() inside the crash handler.
  XELOGE("Thread ID (Host: 0x{:08X} / Guest: 0x{:08X}), handle 0x{:08X}",
         current_thread->thread() ? current_thread->thread()->system_id() : 0,
         current_thread->thread_id(), current_thread->handle());
  // LR is usually the caller, which a crash in a shared stub needs.
  if (guest_function) {
    XELOGE("PC: 0x{:08X}, LR: 0x{:08X}",
           guest_function->MapMachineCodeToGuestAddress(pc),
           uint32_t(context->lr));
  } else {
    XELOGE(
        "PC: unavailable (unmapped host JIT address 0x{:016X}), LR: 0x{:08X}",
        pc, uint32_t(context->lr));
  }
  if (fault->kind == XE_FAULT_ACCESS) {
    XELOGE("Access Violation: {} at 0x{:016X}", FaultAccessName(fault),
           fault->address);
  } else {
    XELOGE("Illegal Instruction");
  }
  // Guest registers that the host has in its own are old in the context, so
  // those are here too, with the code around the instruction.
  XELOGE("Host PC: 0x{:016X}", pc);
#if XE_ARCH_ARM64
  constexpr unsigned kHostRegisters = 32;
#else
  constexpr unsigned kHostRegisters = 16;
#endif
  for (unsigned i = 0; i < kHostRegisters; i += 4) {
    XELOGE(" h{:<2} = {:016X} {:016X} {:016X} {:016X}", i,
           xe_fault_register(fault, i), xe_fault_register(fault, i + 1),
           xe_fault_register(fault, i + 2), xe_fault_register(fault, i + 3));
  }
  if (guest_function) {
    const auto* code = static_cast<const cpu::GuestFunction*>(guest_function);
    const uint64_t start = uint64_t(uintptr_t(code->machine_code()));
    const uint64_t end = start + code->machine_code_length();
    for (uint64_t at = pc - std::min<uint64_t>(pc - start, 64);
         at < std::min<uint64_t>(end, pc + 32);) {
      char line[16 * 2 + 1];
      const uint64_t from = at;
      size_t length = 0;
      for (; at < end && length < 32; ++at, length += 2) {
        std::snprintf(line + length, 3, "%02X",
                      *reinterpret_cast<const uint8_t*>(uintptr_t(at)));
      }
      XELOGE(" {:016X}: {}", from, static_cast<const char*>(line));
    }
  }
  for (int i = 0; i < 32; i += 4) {
    XELOGE(" r{:<2} = {:016X} {:016X} {:016X} {:016X}", i, context->r[i],
           context->r[i + 1], context->r[i + 2], context->r[i + 3]);
  }
  for (int i = 0; i < 32; i += 4) {
    XELOGE(" f{:<2} = {} {} {} {}", i, context->f[i], context->f[i + 1],
           context->f[i + 2], context->f[i + 3]);
  }
  for (int i = 0; i < 128; i += 2) {
    const auto& a = context->v[i];
    const auto& b = context->v[i + 1];
    XELOGE(
        " v{:<3} = [{:08X} {:08X} {:08X} {:08X}] [{:08X} {:08X} {:08X} "
        "{:08X}]",
        i, a.u32[0], a.u32[1], a.u32[2], a.u32[3], b.u32[0], b.u32[1], b.u32[2],
        b.u32[3]);
  }
  // Halt the crashed thread without unwinding the rest of the emulator. Host
  // mode suspends self. Fiber mode diverts the resume PC to a halt thunk, since
  // calling Suspend here would yield from inside the exception handler.
  if (current_thread->fiber()) {
    xe_fault_divert(fault, &HaltCrashedFiberThunk);
    return true;
  }
  current_thread->Suspend(nullptr);

  // We should not arrive here!
  assert_always();
  return false;
}

std::string Emulator::RemountAndResolveLaunchPath(
    const std::string& launch_path) {
  if (kernel_state_->title_mount_path_.empty()) {
    return "";
  }

  // Remove previous symbolic links.
  // Some titles can provide root within specific directory.
  kernel_state_->file_system()->UnregisterSymbolicLink(
      kDefaultPartitionSymbolicLink);
  kernel_state_->file_system()->UnregisterSymbolicLink(
      kDefaultGameSymbolicLink);

  // Of the guest's, whichever way the slashes were.
  const std::string file_path =
      xe::utf8::canonicalize_guest_path(xe::utf8::join_guest_paths(
          kernel_state_->title_mount_path_,
          xe::utf8::fix_guest_path_separators(launch_path)));
  const std::string folder = xe::utf8::find_base_guest_path(file_path);

  // Re-register symbolic links to point to the parent directory of the module
  kernel_state_->file_system()->RegisterSymbolicLink(
      kDefaultPartitionSymbolicLink, folder);
  kernel_state_->file_system()->RegisterSymbolicLink(kDefaultGameSymbolicLink,
                                                     folder);
  kernel_state_->title_mount_path_ = folder;

  return file_path;
}

std::string Emulator::FindLaunchModule() {
  std::string path(fmt::format("{}\\", kDefaultGameSymbolicLink));

  auto xam = kernel_state()->GetKernelModule<kernel::xam::XamModule>("xam.xex");

  if (!xam->loader_data().launch_path.empty()) {
    std::string result =
        RemountAndResolveLaunchPath(xam->loader_data().launch_path);
    if (!result.empty()) {
      return result;
    }
  }

  if (!cvars::launch_module.empty()) {
    const std::string launch_module =
        xe::utf8::fix_guest_path_separators(cvars::launch_module);

    // If the module is in a subdirectory, remount game:\ to that subdirectory
    const std::string folder = xe::utf8::find_base_guest_path(launch_module);
    if (!folder.empty() && folder != ".") {
      std::string result = RemountAndResolveLaunchPath(launch_module);
      if (!result.empty()) {
        return result;
      }
    }

    // No subdirectory, just return as guest path
    return path + launch_module;
  }

  return path + "default.xex";
}

static std::string format_version(xex2_version version) {
  // fmt::format doesn't like bit fields we use + to bypass it
  return fmt::format("{}.{}.{}.{}", +version.major, +version.minor,
                     +version.build, +version.qfe);
}

X_STATUS Emulator::CompleteLaunch(const xe::HostPath& path,
                                  const std::string_view module_path) {
  X_STATUS result = PrepareLaunch(path, module_path);
  if (XFAILED(result)) {
    return result;
  }

  // After plugins, which patch code in place.
  auto module = kernel_state_->GetExecutableModule();
  if (module->xex_module()) {
    module->xex_module()->PrecompileDiscoveredFunctions();
    module->xex_module()->PrecompileStaticInitializers();
  }

  // Drops only the launch suspend, so a debugger break still holds.
  main_thread_->Resume();

  return X_STATUS_SUCCESS;
}

bool Emulator::SetupAgain() {
  const X_STATUS result =
      Setup(require_cpu_backend_, nullptr, nullptr, nullptr);
  if (XFAILED(result)) {
    // Reported, and the host stops what there is left of the title.
    xe::FatalError(
        fmt::format("Failed to set the emulator up again: {:08X}", result));
    return false;
  }
  // A title can start another executable and still have files in cache:.
  MountStandardDrives();
  return true;
}

void Emulator::ResetTitleState() {
  title_id_ = std::nullopt;
  title_name_ = "";
  title_version_ = "";
}

X_STATUS Emulator::PrepareLaunch(const xe::HostPath& path,
                                 const std::string_view module_path) {
  // Expose the HDD content partition. Games that resolve saves/DLC to a raw
  // \Device\Harddisk0\Partition1\Content path via XamContentResolve open it
  // directly, not through the save:/dlc: symlinks. Without this the open lands
  // on the NullDevice below and fails, so a title can never see its own
  // existing content and keeps recreating it.
  auto content_device = std::make_unique<vfs::HostPathDevice>(
      "\\Device\\Harddisk0\\Partition1\\Content", content_root_, false, true);
  if (content_device->Initialize()) {
    file_system_->RegisterDevice(std::move(content_device));
  }

  // Setup NullDevices for raw HDD partition accesses
  // Cache/STFC code baked into games tries reading/writing to these
  // By using a NullDevice that just returns success to all IO requests it
  // should allow games to believe cache/raw disk was accessed successfully
  auto null_paths = {std::string("\\Partition0"), std::string("\\Cache0"),
                     std::string("\\Cache1")};
  auto null_device =
      std::make_unique<vfs::NullDevice>("\\Device\\Harddisk0", null_paths);
  if (null_device->Initialize()) {
    file_system_->RegisterDevice(std::move(null_device));
  }

  ResetTitleState();

  // Allow xam to request module loads.
  auto xam = kernel_state()->GetKernelModule<kernel::xam::XamModule>("xam.xex");

  XELOGI("Loading module {}", module_path);
  auto module = kernel_state_->LoadUserModule(module_path);
  if (!module) {
    XELOGE("Failed to load user module {}", path.str());
    return X_STATUS_NOT_FOUND;
  }

  if (!module->is_executable()) {
    kernel_state_->UnloadUserModule(module, false);
    XELOGE("Failed to load user module {}", path.str());
    return X_STATUS_NOT_SUPPORTED;
  }

  X_RESULT result = kernel_state_->ApplyTitleUpdate(module);
  if (XFAILED(result)) {
    XELOGE("Failed to apply title update! Cannot run module {}", path.str());
    return result;
  }

  result = kernel_state_->FinishLoadingUserModule(module);
  if (XFAILED(result)) {
    XELOGE("Failed to initialize user module {}", path.str());
    return result;
  }
  // A XeFu build calls into the modules it imports from without checking they
  // loaded.
  if (module->title_id() == kXeFuTitleId) {
    const auto& missing = module->xex_module()->missing_import_library();
    if (!missing.empty()) {
      XELOGE("XeFu needs {} in {}", missing, path.parent().str());
      ReportMissingXeFuFile(missing);
      return X_STATUS_DLL_NOT_FOUND;
    }
  }
  // Grab the current title ID.
  xex2_opt_execution_info* info = nullptr;
  uint32_t workspace_address = 0;
  module->GetOptHeader(XEX_HEADER_EXECUTION_INFO, &info);

  kernel_state_->memory()
      ->LookupHeapByType(false, 0x1000)
      ->Alloc(module->workspace_size(), 0x1000,
              kMemoryAllocationReserve | kMemoryAllocationCommit,
              kMemoryProtectRead | kMemoryProtectWrite, false,
              &workspace_address);

  if (!info) {
    title_id_ = 0;
    current_disc_number_ = 0;
  } else {
    title_id_ = info->title_id;
    current_disc_number_ = info->disc_number;
    auto title_version = info->version();
    if (title_version.value != 0) {
      title_version_ = format_version(title_version);
    }
  }

  if (title_id_ == kXeFuTitleId) {
    auto compatibility_device = std::make_unique<vfs::HostPathDevice>(
        "\\Device\\Harddisk0\\Partition1\\Compatibility",
        storage_root_ / "compatibility", false);
    if (compatibility_device->Initialize()) {
      file_system_->RegisterDevice(std::move(compatibility_device));
    }
    // xbox.xex and the XeFu builds, which XeFu also writes its config.bin to.
    auto system_device = std::make_unique<vfs::HostPathDevice>(
        "\\Device\\Harddisk0\\SystemPartition\\Compatibility", xefu_path(),
        false);
    if (system_device->Initialize()) {
      file_system_->RegisterDevice(std::move(system_device));
    }
    // The original Xbox game is the disc in the drive, which D: names.
    if (!xbox_disc_path_.empty()) {
      auto disc_device = CreateVfsDevice(xbox_disc_path_, "\\Device\\Cdrom0");
      if (disc_device && disc_device->Initialize()) {
        file_system_->RegisterDevice(std::move(disc_device));
        file_system_->UnregisterSymbolicLink(kDefaultPartitionSymbolicLink);
        file_system_->RegisterSymbolicLink(kDefaultPartitionSymbolicLink,
                                           "\\Device\\Cdrom0");
      }
    }
  }

  // Try and load the resource database (xex only).
  if (module->title_id()) {
    auto xam_state = kernel_state_->xam_state();
    xam_state->LoadTitleSpa(module->title_id(),
                            kernel_state_->module_spa(module));
    if (const auto spa = xam_state->spa_info()) {
      title_name_ =
          spa->title_name(spa->GetExistingLanguage(static_cast<XLanguage>(
              kernel_state_->xconfig()->ReadSetting<uint32_t>(
                  kernel::XCONFIG_USER_CATEGORY,
                  kernel::XCONFIG_USER_LANGUAGE))));
      XELOGI("Title name: {}", title_name_);
    }
  }

  // XeFu goes by the original Xbox game it runs.
  if (title_id_ == kXeFuTitleId && xbox_game_) {
    if (!xbox_game_->title_name.empty()) {
      title_name_ = xbox_game_->title_name;
    }
  }

  // Initialize shader storage asynchronously - pipeline compilation happens in
  // background while the game goes through its normal startup (loading screens,
  // intro videos, etc.). With async_shader_compilation enabled, draws are
  // skipped until pipelines are ready, so this is safe. By the time actual
  // gameplay starts, most cached pipelines should be compiled.
  if (graphics_system_) {
    graphics_system_->InitializeShaderStorage(
        cache_root_, title_id_.value(), false);
  }

  auto main_thread = kernel_state_->LaunchModule(module);
  if (!main_thread) {
    ResetTitleState();
    return X_STATUS_UNSUCCESSFUL;
  }
  main_thread_ = main_thread;


  return X_STATUS_SUCCESS;
}

}  // namespace xe
