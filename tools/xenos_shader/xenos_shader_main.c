/* xenos_shader [--microcode] <d3d9 bytecode> <out>
 *
 * Translates a compiled Direct3D 9 shader (fxc /T vs_3_0 and the like)
 * and writes it as an Xbox 360 shader container, or with --microcode
 * its Xenos microcode alone, big-endian as the console keeps both.
 * What went into the container is printed: the inputs and outputs, and
 * the constants the program defines. C89. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xenos_shader.h"

static const char *usage_name(unsigned usage)
{
   static const char *const names[] = {
      "position", "blendweight", "blendindices", "normal", "psize",
      "texcoord", "tangent", "binormal", "tessfactor", "positiont",
      "color", "fog", "depth", "sample" };
   return usage < sizeof(names) / sizeof(names[0]) ? names[usage] : "?";
}

int main(int argc, char **argv)
{
   xenos_shader_t shader;
   uint32_t *tokens;
   unsigned char word[4];
   unsigned char *container = NULL;
   size_t container_bytes   = 0;
   char error[128];
   long bytes;
   size_t i, count;
   FILE *file;
   int bare = argc == 4 && !strcmp(argv[1], "--microcode");
   if (argc != 3 && !bare)
   {
      fprintf(stderr, "usage: %s [--microcode] <d3d9 bytecode> <out>\n"
            "Writes the Xbox 360 container of the shader, or with\n"
            "--microcode its Xenos microcode alone.\n", argv[0]);
      return 2;
   }
   argv += bare;
   file = fopen(argv[1], "rb");
   if (!file || fseek(file, 0, SEEK_END) || (bytes = ftell(file)) < 4
         || fseek(file, 0, SEEK_SET))
   {
      fprintf(stderr, "%s: cannot read\n", argv[1]);
      return 1;
   }
   count  = (size_t)bytes / 4;
   tokens = (uint32_t*)malloc(count * 4);
   if (!tokens)
      return 1;
   /* The token stream is little-endian */
   for (i = 0; i < count; i++)
   {
      if (fread(word, 1, 4, file) != 4)
         return 1;
      tokens[i] = word[0] | ((uint32_t)word[1] << 8)
         | ((uint32_t)word[2] << 16) | ((uint32_t)word[3] << 24);
   }
   fclose(file);
   if (!xenos_shader_from_d3d9(tokens, count, &shader))
   {
      fprintf(stderr, "%s: %s\n", argv[1], shader.error);
      free(tokens);
      return 1;
   }
   if (!bare && !xenos_shader_container(&shader, tokens, count, &container,
            &container_bytes, error))
   {
      fprintf(stderr, "%s: %s\n", argv[1], error);
      free(tokens);
      xenos_shader_free(&shader);
      return 1;
   }
   free(tokens);
   file = fopen(argv[2], "wb");
   if (!file)
   {
      fprintf(stderr, "%s: cannot write\n", argv[2]);
      return 1;
   }
   if (container)
   {
      if (fwrite(container, 1, container_bytes, file) != container_bytes)
         return 1;
      free(container);
   }
   for (i = 0; bare && i < shader.code_words; i++)
   {
      word[0] = (unsigned char)(shader.code[i] >> 24);
      word[1] = (unsigned char)(shader.code[i] >> 16);
      word[2] = (unsigned char)(shader.code[i] >> 8);
      word[3] = (unsigned char)shader.code[i];
      if (fwrite(word, 1, 4, file) != 4)
         return 1;
   }
   if (fclose(file))
      return 1;
   printf("%s shader, %lu instructions, %u registers, %lu bytes of %s\n",
         shader.is_vertex ? "vertex" : "pixel",
         (unsigned long)(shader.code_words / 3), shader.register_count,
         (unsigned long)(bare ? shader.code_words * 4 : container_bytes),
         bare ? "microcode" : "container");
   for (i = 0; i < shader.input_count; i++)
      if (shader.is_vertex)
         printf("input %s%u: r%u, fetched at %u\n",
               usage_name(shader.inputs[i].usage),
               shader.inputs[i].usage_index,
               shader.inputs[i].slot_register,
               shader.inputs[i].fetch_address);
      else
         printf("input %s%u: r%u\n", usage_name(shader.inputs[i].usage),
               shader.inputs[i].usage_index,
               shader.inputs[i].slot_register);
   if (shader.writes_position)
      printf("output position\n");
   if (shader.writes_point_size)
      printf("output point size\n");
   for (i = 0; i < shader.output_count; i++)
      printf("output %s%u: interpolator %u\n",
            usage_name(shader.outputs[i].usage),
            shader.outputs[i].usage_index,
            shader.outputs[i].slot_register);
   for (i = 0; i < 4; i++)
      if (shader.color_mask & (1u << i))
         printf("output colour %u\n", (unsigned)i);
   for (i = 0; i < 32; i++)
      if (shader.sampler_mask & (1u << i))
         printf("sampler %u\n", (unsigned)i);
   for (i = 0; i < shader.literal_count; i++)
      printf("constant c%u = %.9g %.9g %.9g %.9g\n",
            shader.literals[i].constant_register,
            shader.literals[i].value[0], shader.literals[i].value[1],
            shader.literals[i].value[2], shader.literals[i].value[3]);
   xenos_shader_free(&shader);
   return 0;
}
