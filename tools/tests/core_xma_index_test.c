/* xe_xma_context_index (libretro/core_xma_decoder_state.h): which XMA
 * context a guest address names, and that an address naming none is
 * told apart. */
#include <stdio.h>

#include "libretro/core_xma_decoder_state.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

int main(void) {
  const uint32_t first = 0x40010000u;
  const uint32_t bytes = XE_XMA_CONTEXT_BYTES * XE_XMA_CONTEXTS;
  CHECK(XE_XMA_CONTEXT_BYTES == 64 && XE_XMA_CONTEXTS == 320);
  CHECK(xe_xma_context_index(first, first) == 0);
  CHECK(xe_xma_context_index(first, first + 64) == 1);
  CHECK(xe_xma_context_index(first, first + 63) == 0);
  CHECK(xe_xma_context_index(first, first + bytes - 64) == 319);
  CHECK(xe_xma_context_index(first, first + bytes - 1) == 319);
  /* One past the last, one before the first, null and far away: none of
   * them a context. The index of the second was used as it came, -1. */
  CHECK(xe_xma_context_index(first, first + bytes) == -1);
  CHECK(xe_xma_context_index(first, first - 1) == -1);
  CHECK(xe_xma_context_index(first, first - 64) == -1);
  CHECK(xe_xma_context_index(first, 0) == -1);
  CHECK(xe_xma_context_index(first, 0xFFFFFFFFu) == -1);
  /* Before the contexts exist nothing is one. */
  CHECK(xe_xma_context_index(0, 0) == -1);
  CHECK(xe_xma_context_index(0, 64) == -1);
  /* Contexts at the top of the address space. */
  CHECK(xe_xma_context_index(0xFFFFB000u, 0xFFFFB040u) == 1);
  CHECK(xe_xma_context_index(0xFFFFB000u, 0xFFFFFFFFu) == 319);
  CHECK(xe_xma_context_index(0xFFFFF000u, 0xFFFFFFFFu) == 63);
  if (failures) return 1;
  printf("PASS: XMA contexts found by address, and addresses that are no "
         "context's told apart\n");
  return 0;
}
