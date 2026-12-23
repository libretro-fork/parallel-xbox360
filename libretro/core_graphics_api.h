#ifndef XENIA_LIBRETRO_CORE_GRAPHICS_API_H_
#define XENIA_LIBRETRO_CORE_GRAPHICS_API_H_

#include <string.h>

#include <retro_inline.h>

/* Which of the core's GPU backends a load uses, from the Graphics API
 * option and the hardware context the frontend prefers. */

#define XE_GRAPHICS_API_VULKAN 0
#define XE_GRAPHICS_API_D3D12 1

/* retro_hw_context_type's numbers for the two, so that this header needs
 * no other. */
#define XE_GRAPHICS_CONTEXT_VULKAN 6u
#define XE_GRAPHICS_CONTEXT_D3D12 9u

/* @option is the option's value: "vulkan" and "d3d12" name a backend, and
 * anything else, a null among it, is "auto".
 *
 * Auto follows the frontend: @preferred is what
 * RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER stored, and @preferred_known
 * whether it stored anything - it does so also when it returns false, which
 * is how a frontend that may not change its video driver says which one it
 * runs. A frontend on Direct3D 12 gets Direct3D 12, one on Vulkan gets
 * Vulkan, and one on anything else, or that does not say, gets Vulkan, the
 * backend every host has.
 *
 * Direct3D 12 is used only where @d3d12_usable says a device can be made;
 * Vulkan otherwise, whatever was asked. */
static INLINE int xe_graphics_api_pick(const char *option,
    int preferred_known, unsigned preferred, int d3d12_usable) {
  if (option && !strcmp(option, "vulkan")) return XE_GRAPHICS_API_VULKAN;
  if (!d3d12_usable) return XE_GRAPHICS_API_VULKAN;
  if (option && !strcmp(option, "d3d12")) return XE_GRAPHICS_API_D3D12;
  if (preferred_known && preferred == XE_GRAPHICS_CONTEXT_D3D12)
    return XE_GRAPHICS_API_D3D12;
  return XE_GRAPHICS_API_VULKAN;
}

#endif /* XENIA_LIBRETRO_CORE_GRAPHICS_API_H_ */
