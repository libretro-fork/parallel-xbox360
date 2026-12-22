/* The capture pass's two DXIL modules as the renderer makes them: built,
 * the same bytes every time, and a DXBC container holding DXIL. With a
 * directory argument both are written there (capture.dxil, capture_ms.dxil)
 * for a validator. MSVC C89. */
#include "upscaler_capture.h"
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(condition) do { if (!(condition)) { \
   printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)

static int has_part(const XeDxilShaderBinary *binary, const char *fourcc)
{
   size_t i;
   for (i = 32; i + 4 <= binary->size; i += 4)
      if (!memcmp(binary->data + i, fourcc, 4)) return 1;
   return 0;
}

int main(int argc, char **argv)
{
   static const char *names[2] = {"capture.dxil", "capture_ms.dxil"};
   XeDxilShaderBinary first[2], again;
   char path[1024];
   FILE *file;
   int i;
   memset(first, 0, sizeof(first));
   for (i = 0; i < 2; i++)
   {
      CHECK(xe_dxil_build_upscaler_capture(i, &first[i]));
      if (failures) return 1;
      CHECK(first[i].size > 64 && !memcmp(first[i].data, "DXBC", 4));
      CHECK(has_part(&first[i], "DXIL") && has_part(&first[i], "PSV0"));
      memset(&again, 0, sizeof(again));
      CHECK(xe_dxil_build_upscaler_capture(i, &again));
      CHECK(again.size == first[i].size && !memcmp(again.data, first[i].data, again.size));
      xe_dxil_shader_binary_free(&again);
      if (argc > 1 && strlen(argv[1]) + 32 < sizeof(path))
      {
         sprintf(path, "%s/%s", argv[1], names[i]);
         file = fopen(path, "wb");
         CHECK(file && fwrite(first[i].data, 1, first[i].size, file) == first[i].size);
         if (file) fclose(file);
      }
   }
   /* A multisampled source is another module. */
   CHECK(first[0].size != first[1].size ||
       memcmp(first[0].data, first[1].data, first[0].size));
   /* A binary that is not empty is refused, not leaked over. */
   CHECK(!xe_dxil_build_upscaler_capture(0, &first[0]));
   CHECK(!xe_dxil_build_upscaler_capture(0, NULL));
   xe_dxil_shader_binary_free(&first[0]);
   xe_dxil_shader_binary_free(&first[1]);
   if (failures) { printf("%d failure(s)\n", failures); return 1; }
   printf("upscaler capture DXIL modules: all passed\n");
   return 0;
}
