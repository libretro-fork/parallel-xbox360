/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/vulkan/vulkan_provider.h"

#include <vector>

#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/ui/vulkan/vulkan_presenter.h"

namespace xe {
namespace ui {
namespace vulkan {

#ifdef XENIA_LIBRETRO
static VulkanInstance* s_external_instance = nullptr;
static VulkanDevice* s_external_device = nullptr;

void VulkanProvider::SetExternal(VulkanInstance* const instance,
                                 VulkanDevice* const device) {
  s_external_instance = instance;
  s_external_device = device;
}
#endif

std::unique_ptr<VulkanProvider> VulkanProvider::Create(
    const bool with_gpu_emulation, const bool with_presentation) {
  std::unique_ptr<VulkanProvider> provider(new VulkanProvider());

#ifdef XENIA_LIBRETRO
  if (s_external_instance && s_external_device) {
    provider->external_instance_ = s_external_instance;
    provider->external_device_ = s_external_device;
    XELOGI("Vulkan: on the device shared with the frontend");
    return provider;
  }
#endif

  provider->vulkan_instance_ = VulkanInstance::Create(false, 0);
  if (!provider->vulkan_instance_) {
    return nullptr;
  }

  std::vector<VkPhysicalDevice> physical_devices;
  provider->vulkan_instance_->EnumeratePhysicalDevices(physical_devices);

  if (physical_devices.empty()) {
    XELOGW("No Vulkan physical devices available");
    return nullptr;
  }

  const VulkanInstance::Functions& ifn =
      provider->vulkan_instance_->functions();

  XELOGW(
      "Available Vulkan physical devices (use the 'vulkan_device' "
      "configuration variable to force a specific device):");
  for (size_t physical_device_index = 0;
       physical_device_index < physical_devices.size();
       ++physical_device_index) {
    VkPhysicalDeviceProperties physical_device_properties;
    ifn.vkGetPhysicalDeviceProperties(physical_devices[physical_device_index],
                                      &physical_device_properties);
    XELOGW("* {}: {}", physical_device_index,
           physical_device_properties.deviceName);
  }

  {
    for (const VkPhysicalDevice physical_device : physical_devices) {
      provider->vulkan_device_ = VulkanDevice::CreateIfSupported(
          provider->vulkan_instance_.get(), physical_device, with_gpu_emulation,
          false);
      if (provider->vulkan_device_) {
        break;
      }
    }

    if (!provider->vulkan_device_) {
      XELOGW(
          "Couldn't choose a compatible Vulkan physical device or initialize a "
          "Vulkan logical device");
      return nullptr;
    }
  }

  return provider;
}

std::unique_ptr<Presenter> VulkanProvider::CreatePresenter() {
  return VulkanPresenter::Create(vulkan_device());
}

}  // namespace vulkan
}  // namespace ui
}  // namespace xe
