/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/vulkan/vulkan_instance.h"

#include <cstdlib>
#include <utility>
#include <vector>

#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/platform.h"
#include "libretro/core_wanted_names.h"
#include "xenia/ui/vulkan/vulkan_device.h"
#include "xenia/ui/vulkan/vulkan_util.h"

#if XE_PLATFORM_LINUX || XE_PLATFORM_MAC
#include <dlfcn.h>
#elif XE_PLATFORM_WIN32
#include "xenia/base/platform_win.h"

#endif

namespace xe {
namespace ui {
namespace vulkan {

std::unique_ptr<VulkanInstance> VulkanInstance::Create() {
  std::unique_ptr<VulkanInstance> vulkan_instance(new VulkanInstance());

  // Load the loader library.

  Functions& ifn = vulkan_instance->functions_;

  bool functions_loaded = true;
#if XE_PLATFORM_LINUX || XE_PLATFORM_MAC
#if XE_PLATFORM_ANDROID
  const char* const loader_library_name = "libvulkan.so";
#elif XE_PLATFORM_MAC
  const char* const loader_library_name = "libvulkan.1.dylib";
#else
  const char* const loader_library_name = "libvulkan.so.1";
#endif
  // http://developer.download.nvidia.com/mobile/shield/assets/Vulkan/UsingtheVulkanAPI.pdf
  vulkan_instance->loader_ = dlopen(loader_library_name, RTLD_NOW | RTLD_LOCAL);
  if (!vulkan_instance->loader_) {
    XELOGE("Failed to load {}", loader_library_name);
    return nullptr;
  }
#define XE_VULKAN_LOAD_LOADER_FUNCTION(name)                             \
  functions_loaded &=                                                    \
      (ifn.name = PFN_##name(dlsym(vulkan_instance->loader_, #name))) != \
      nullptr;
#elif XE_PLATFORM_WIN32
  // Use an installed Vulkan loader; the core never downloads a runtime.
  auto vulkan_dir =
      xe::filesystem::GetExecutablePath().parent_path() / "Vulkan";
  auto loader_path = xe::path_to_utf16(vulkan_dir / "vulkan-1.dll");
  vulkan_instance->loader_ =
      LoadLibraryW(reinterpret_cast<LPCWSTR>(loader_path.c_str()));
  if (!vulkan_instance->loader_) {
    vulkan_instance->loader_ = LoadLibraryW(L"vulkan-1.dll");
  }
  if (!vulkan_instance->loader_) {
    XELOGE("Failed to load vulkan-1.dll");
    return nullptr;
  }
#define XE_VULKAN_LOAD_LOADER_FUNCTION(name)                 \
  functions_loaded &= (ifn.name = PFN_##name(GetProcAddress( \
                           vulkan_instance->loader_, #name))) != nullptr;
#else
#error No Vulkan loader library loading provided for the target platform.
#endif
  XE_VULKAN_LOAD_LOADER_FUNCTION(vkGetInstanceProcAddr);
  XE_VULKAN_LOAD_LOADER_FUNCTION(vkDestroyInstance);
#undef XE_VULKAN_LOAD_LOADER_FUNCTION
  if (!functions_loaded) {
    XELOGE("Failed to get Vulkan loader function pointers");
    return nullptr;
  }

  // Load global functions.

  functions_loaded &=
      (ifn.vkCreateInstance = PFN_vkCreateInstance(
           ifn.vkGetInstanceProcAddr(nullptr, "vkCreateInstance"))) != nullptr;
  functions_loaded &=
      (ifn.vkEnumerateInstanceExtensionProperties =
           PFN_vkEnumerateInstanceExtensionProperties(ifn.vkGetInstanceProcAddr(
               nullptr, "vkEnumerateInstanceExtensionProperties"))) != nullptr;
  if (!functions_loaded) {
    XELOGE(
        "Failed to get Vulkan global function pointers via "
        "vkGetInstanceProcAddr");
    return nullptr;
  }
  // Available since Vulkan 1.1. If this is nullptr, it's a Vulkan 1.0 instance.
  ifn.vkEnumerateInstanceVersion = PFN_vkEnumerateInstanceVersion(
      ifn.vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));

  // Get the API version.

  if (ifn.vkEnumerateInstanceVersion) {
    ifn.vkEnumerateInstanceVersion(&vulkan_instance->api_version_);
  }

  // Enable extensions.

  xe_wanted_names extensions = {};
  if (vulkan_instance->api_version_ >= VK_MAKE_API_VERSION(0, 1, 1, 0)) {
    vulkan_instance->extensions_.ext_1_1_KHR_get_physical_device_properties2 =
        true;
  } else {
    // #60.
    xe_wanted_add(&extensions, "VK_KHR_get_physical_device_properties2",
                  &vulkan_instance->extensions_
                       .ext_1_1_KHR_get_physical_device_properties2);
  }
  // #129.
  xe_wanted_add(&extensions, "VK_EXT_debug_utils",
                &vulkan_instance->extensions_.ext_EXT_debug_utils);
  // #395.
  xe_wanted_add(&extensions, "VK_KHR_portability_enumeration",
                &vulkan_instance->extensions_.ext_KHR_portability_enumeration);
  {
    std::vector<VkExtensionProperties> supported_extensions;
    const VkResult enumerate_result =
        util::Enumerate(supported_extensions,
                        [&ifn](uint32_t* count, VkExtensionProperties* data) {
                          return ifn.vkEnumerateInstanceExtensionProperties(
                              nullptr, count, data);
                        });
    if (enumerate_result != VK_SUCCESS) {
      XELOGW("Failed to get the Vulkan instance extensions");
      return nullptr;
    }
    for (const VkExtensionProperties& supported_extension :
         supported_extensions) {
      xe_wanted_found(&extensions, supported_extension.extensionName);
    }
  }

  // Create the instance.

  VkApplicationInfo application_info;
  application_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  application_info.pNext = nullptr;
  application_info.pApplicationName = "Xenia";
  application_info.applicationVersion = 1;
  application_info.pEngineName = nullptr;
  application_info.engineVersion = 0;
  // "The patch version number specified in apiVersion is ignored when creating
  // an instance object."
  // "Vulkan 1.0 implementations were required to return
  // VK_ERROR_INCOMPATIBLE_DRIVER if apiVersion was larger than 1.0."
  application_info.apiVersion =
      vulkan_instance->api_version_ >= VK_MAKE_API_VERSION(0, 1, 1, 0)
          ? VulkanDevice::kHighestUsedApiMinorVersion
          : VK_MAKE_API_VERSION(0, 1, 0, 0);

  VkInstanceCreateInfo instance_create_info;
  instance_create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  instance_create_info.pNext = nullptr;
  instance_create_info.flags = 0;
  // VK_KHR_get_physical_device_properties2 is needed to get the portability
  // subset features.
  if (vulkan_instance->extensions_.ext_KHR_portability_enumeration &&
      vulkan_instance->extensions_
          .ext_1_1_KHR_get_physical_device_properties2) {
    instance_create_info.flags |=
        VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
  }
  instance_create_info.pApplicationInfo = &application_info;
  instance_create_info.enabledLayerCount = 0;
  instance_create_info.ppEnabledLayerNames = nullptr;
  instance_create_info.enabledExtensionCount = extensions.taken_count;
  instance_create_info.ppEnabledExtensionNames = extensions.taken;

  const VkResult instance_create_result = ifn.vkCreateInstance(
      &instance_create_info, nullptr, &vulkan_instance->instance_);

  if (instance_create_result != VK_SUCCESS) {
    XELOGE("Failed to create a Vulkan instance: {}",
           vk::to_string(vk::Result(instance_create_result)));
    return nullptr;
  }

  // Load instance functions.

#define XE_UI_VULKAN_FUNCTION(name)                                     \
  functions_loaded &= (ifn.name = PFN_##name(ifn.vkGetInstanceProcAddr( \
                           vulkan_instance->instance_, #name))) != nullptr;

  // Vulkan 1.0.
#include "xenia/ui/vulkan/functions/instance_1_0.inc"

  // Extensions promoted to a Vulkan version supported by the instance.
#define XE_UI_VULKAN_FUNCTION_PROMOTED(extension_name, core_name) \
  functions_loaded &=                                             \
      (ifn.core_name = PFN_##core_name(ifn.vkGetInstanceProcAddr( \
           vulkan_instance->instance_, #core_name))) != nullptr;
  if (vulkan_instance->api_version_ >= VK_MAKE_API_VERSION(0, 1, 1, 0)) {
#include "xenia/ui/vulkan/functions/instance_1_1_khr_get_physical_device_properties2.inc"
  }
#undef XE_UI_VULKAN_FUNCTION_PROMOTED

  // Non-promoted extensions, and extensions promoted to a Vulkan version not
  // supported by the instance.
#define XE_UI_VULKAN_FUNCTION_PROMOTED(extension_name, core_name) \
  functions_loaded &=                                             \
      (ifn.core_name = PFN_##core_name(ifn.vkGetInstanceProcAddr( \
           vulkan_instance->instance_, #extension_name))) != nullptr;
  if (vulkan_instance->api_version_ < VK_MAKE_API_VERSION(0, 1, 1, 0)) {
    if (vulkan_instance->extensions_
            .ext_1_1_KHR_get_physical_device_properties2) {
#include "xenia/ui/vulkan/functions/instance_1_1_khr_get_physical_device_properties2.inc"
    }
  }
  if (vulkan_instance->extensions_.ext_EXT_debug_utils) {
#include "xenia/ui/vulkan/functions/instance_ext_debug_utils.inc"
  }
#undef XE_UI_VULKAN_FUNCTION_PROMOTED

#undef XE_UI_VULKAN_FUNCTION

  if (!functions_loaded) {
    XELOGE("Failed to get all Vulkan instance function pointers");
    return nullptr;
  }

  // Log instance properties.

  XELOGI("Vulkan instance API version {}.{}.{}. Enabled extensions:",
         VK_VERSION_MAJOR(vulkan_instance->api_version_),
         VK_VERSION_MINOR(vulkan_instance->api_version_),
         VK_VERSION_PATCH(vulkan_instance->api_version_));
  for (uint32_t enabled_extension_index = 0;
       enabled_extension_index < instance_create_info.enabledExtensionCount;
       ++enabled_extension_index) {
    XELOGI(
        "* {}",
        instance_create_info.ppEnabledExtensionNames[enabled_extension_index]);
  }

  return vulkan_instance;
}

#ifdef XENIA_LIBRETRO
std::unique_ptr<VulkanInstance> VulkanInstance::CreateExternal(
    const VkInstance instance,
    const PFN_vkGetInstanceProcAddr get_instance_proc_addr,
    const uint32_t api_version) {
  std::unique_ptr<VulkanInstance> vulkan_instance(new VulkanInstance());
  vulkan_instance->owns_instance_ = false;
  vulkan_instance->instance_ = instance;
  vulkan_instance->api_version_ = api_version;
  // Only what the device needs from the instance: the frontend made it, so
  // nothing optional of its extensions is assumed beyond Vulkan 1.1's
  // promoted physical device properties.
  vulkan_instance->extensions_.ext_1_1_KHR_get_physical_device_properties2 =
      api_version >= VK_MAKE_API_VERSION(0, 1, 1, 0);

  Functions& ifn = vulkan_instance->functions_;
  ifn.vkGetInstanceProcAddr = get_instance_proc_addr;
  bool functions_loaded = true;
#define XE_UI_VULKAN_FUNCTION(name)                                     \
  functions_loaded &= (ifn.name = PFN_##name(ifn.vkGetInstanceProcAddr( \
                           vulkan_instance->instance_, #name))) != nullptr;
#include "xenia/ui/vulkan/functions/instance_1_0.inc"
#define XE_UI_VULKAN_FUNCTION_PROMOTED(extension_name, core_name) \
  functions_loaded &=                                             \
      (ifn.core_name = PFN_##core_name(ifn.vkGetInstanceProcAddr( \
           vulkan_instance->instance_, #core_name))) != nullptr;
  if (vulkan_instance->extensions_
          .ext_1_1_KHR_get_physical_device_properties2) {
#include "xenia/ui/vulkan/functions/instance_1_1_khr_get_physical_device_properties2.inc"
  }
#undef XE_UI_VULKAN_FUNCTION_PROMOTED
#undef XE_UI_VULKAN_FUNCTION
  if (!functions_loaded) {
    XELOGE("Failed to get the frontend's Vulkan instance function pointers");
    return nullptr;
  }
  XELOGI("Vulkan instance: the frontend's, API version {}.{}.{}",
         VK_VERSION_MAJOR(api_version), VK_VERSION_MINOR(api_version),
         VK_VERSION_PATCH(api_version));
  return vulkan_instance;
}
#endif

VulkanInstance::~VulkanInstance() {
  if (instance_ && owns_instance_) {
    functions_.vkDestroyInstance(instance_, nullptr);
  }

#if XE_PLATFORM_LINUX || XE_PLATFORM_MAC
  if (loader_) {
    dlclose(loader_);
  }
#elif XE_PLATFORM_WIN32
  if (loader_) {
    FreeLibrary(loader_);
  }
#endif
}

void VulkanInstance::EnumeratePhysicalDevices(
    std::vector<VkPhysicalDevice>& physical_devices_out) const {
  const VkResult result = util::Enumerate(
      physical_devices_out, [this](uint32_t* count, VkPhysicalDevice* data) {
        return functions_.vkEnumeratePhysicalDevices(instance_, count, data);
      });
  if (result != VK_SUCCESS) {
    physical_devices_out.clear();
  }
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe
