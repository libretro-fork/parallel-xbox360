/* libretro/core_graphics_api.h: the backend a load uses for each value of
 * the Graphics API option and each thing a frontend says about its driver. */
#include <stdio.h>

#include "libretro/core_graphics_api.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

#define VK XE_GRAPHICS_API_VULKAN
#define DX XE_GRAPHICS_API_D3D12

int main(void) {
  unsigned context;
  int known;

  /* Auto, on a host with Direct3D 12: the frontend's driver when it is
   * one of the two, whether or not the frontend may switch (which this
   * never hears of), and Vulkan for every other driver. */
  CHECK(xe_graphics_api_pick("auto", 1, XE_GRAPHICS_CONTEXT_D3D12, 1) == DX);
  CHECK(xe_graphics_api_pick("auto", 1, XE_GRAPHICS_CONTEXT_VULKAN, 1) == VK);
  for (context = 0; context < 16; ++context) {
    int expected = context == XE_GRAPHICS_CONTEXT_D3D12 ? DX : VK;
    CHECK(xe_graphics_api_pick("auto", 1, context, 1) == expected);
    CHECK(xe_graphics_api_pick(NULL, 1, context, 1) == expected);
    CHECK(xe_graphics_api_pick("", 1, context, 1) == expected);
    CHECK(xe_graphics_api_pick("Vulkan", 1, context, 1) == expected);
    CHECK(xe_graphics_api_pick("d3d11", 1, context, 1) == expected);
  }
  CHECK(xe_graphics_api_pick("auto", 1, 0x7FFFFFFFu, 1) == VK);

  /* A frontend that does not say: Vulkan, whatever is in the variable. */
  CHECK(xe_graphics_api_pick("auto", 0, XE_GRAPHICS_CONTEXT_D3D12, 1) == VK);
  CHECK(xe_graphics_api_pick(NULL, 0, 0x7FFFFFFFu, 1) == VK);

  /* A named backend, whatever the frontend runs or says. */
  for (known = 0; known < 2; ++known) {
    for (context = 0; context < 16; ++context) {
      CHECK(xe_graphics_api_pick("vulkan", known, context, 1) == VK);
      CHECK(xe_graphics_api_pick("d3d12", known, context, 1) == DX);
      /* No Direct3D 12 on this host: Vulkan for everything. */
      CHECK(xe_graphics_api_pick("vulkan", known, context, 0) == VK);
      CHECK(xe_graphics_api_pick("d3d12", known, context, 0) == VK);
      CHECK(xe_graphics_api_pick("auto", known, context, 0) == VK);
      CHECK(xe_graphics_api_pick(NULL, known, context, 0) == VK);
    }
  }

  if (failures) {
    printf("core_graphics_api_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_graphics_api_test: ok\n");
  return 0;
}
