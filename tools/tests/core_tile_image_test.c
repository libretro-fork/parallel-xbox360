/* A picture in a texture that is as large, larger or smaller. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core_tile_image.h"

#define CHECK(x) do { if (!(x)) { \
  fprintf(stderr, "FAIL %u: %s\n", (unsigned)__LINE__, #x); abort(); } } while (0)

int main(void) {
  uint8_t rgba[3 * 2 * 4], *out;
  uint32_t i, stride, rows, x, y;
  for (i = 0; i < sizeof(rgba); ++i) rgba[i] = (uint8_t)(i + 1);

  for (stride = 0; stride < 24; ++stride)
    for (rows = 0; rows < 5; ++rows) {
      const uint64_t bytes = xe_tile_bytes(stride, rows, 3, 2);
      CHECK(bytes <= (uint64_t)stride * rows);
      /* Just the bytes it says it writes, and none of the gaps. */
      out = (uint8_t *)malloc(bytes ? (size_t)bytes : 1);
      CHECK(out);
      memset(out, 0, (size_t)bytes);
      xe_tile_write_argb(out, stride, rows, rgba, 3, 2);
      for (i = 0; i < bytes; ++i) {
        x = i % stride / 4;
        y = i / stride;
        if (i % stride >= stride / 4 * 4 || x >= 3)
          CHECK(!out[i]);
        else
          CHECK(out[i] == rgba[(y * 3 + x) * 4 + (i % stride % 4 + 3) % 4]);
      }
      free(out);
    }
  CHECK(xe_tile_bytes(256, 64, 64, 64) == 16384);
  CHECK(xe_tile_bytes(0xFFFFFFFFu, 0xFFFFFFFFu, 64, 64) ==
      (uint64_t)63 * 0xFFFFFFFFu + 256);
  CHECK(!xe_tile_bytes(3, 64, 64, 64) && !xe_tile_bytes(256, 64, 0, 64));
  puts("PASS: a picture in a texture of any size, and nothing past it");
  return 0;
}
