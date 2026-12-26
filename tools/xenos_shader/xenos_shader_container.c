/* The Xbox 360's shader container around translated microcode. C89.
 *
 * Big-endian throughout:
 *
 *    header        magic, where the microcode part starts, its size,
 *                  where the constant table, the definitions and the
 *                  shader's description are
 *    constants     its size, then Direct3D 9's constant table (the
 *                  bytecode's CTAB comment without those four letters)
 *    definitions   the float constants the program defines itself
 *    description   the microcode's size, the registers and
 *                  interpolators used, where a vertex shader's fetches
 *                  and exports are for Direct3D to rewrite
 *    microcode     the defined constants' values, then the program
 *
 * Every field written here was read off shaders the console's own
 * compiler built; README.md says which of them are understood and
 * which are only copied. */
#include "xenos_shader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XC_MAGIC      0x102A1100u
#define XC_USAGE_COLOR 10

typedef struct xc_buffer
{
   unsigned char *bytes;
   size_t size;
   size_t capacity;
   int failed;
} xc_buffer_t;

static void xc_reserve(xc_buffer_t *buffer, size_t more)
{
   if (buffer->failed || buffer->size + more <= buffer->capacity)
      return;
   {
      size_t capacity      = (buffer->size + more) * 2 + 256;
      unsigned char *bytes = (unsigned char*)realloc(buffer->bytes, capacity);
      if (!bytes)
      {
         buffer->failed = 1;
         return;
      }
      buffer->bytes    = bytes;
      buffer->capacity = capacity;
   }
}

static void xc_store(unsigned char *at, uint32_t value)
{
   at[0] = (unsigned char)(value >> 24);
   at[1] = (unsigned char)(value >> 16);
   at[2] = (unsigned char)(value >> 8);
   at[3] = (unsigned char)value;
}

static void xc_put(xc_buffer_t *buffer, uint32_t value)
{
   xc_reserve(buffer, 4);
   if (buffer->failed)
      return;
   xc_store(buffer->bytes + buffer->size, value);
   buffer->size += 4;
}

/* The constant table, its fields turned from little-endian to
 * big-endian: @table is it as the bytecode has it. */
typedef struct xc_table
{
   const unsigned char *from;
   unsigned char *to;
   unsigned char *turned;     /* a byte for each byte already done */
   size_t size;
   int failed;
} xc_table_t;

static uint32_t xc_little(const xc_table_t *table, size_t at, unsigned bytes)
{
   uint32_t value = 0;
   unsigned i;
   for (i = 0; i < bytes; i++)
      value |= (uint32_t)table->from[at + i] << (8 * i);
   return value;
}

static int xc_turn(xc_table_t *table, size_t at, unsigned bytes)
{
   unsigned i;
   if (table->failed || at > table->size || bytes > table->size - at)
   {
      table->failed = 1;
      return 0;
   }
   if (table->turned[at])
      return 1;
   for (i = 0; i < bytes; i++)
   {
      table->to[at + i]     = table->from[at + bytes - 1 - i];
      table->turned[at + i] = 1;
   }
   return 1;
}

static void xc_type(xc_table_t *table, size_t at, unsigned depth)
{
   unsigned i, members;
   size_t list;
   /* Class, type, rows, columns, elements, members; then the members */
   if (!at || depth > 16 || table->failed)
      return;
   if (at <= table->size && table->size - at >= 16 && table->turned[at])
      return;
   for (i = 0; i < 6; i++)
      if (!xc_turn(table, at + 2 * i, 2))
         return;
   if (!xc_turn(table, at + 12, 4))
      return;
   members = xc_little(table, at + 10, 2);
   list    = xc_little(table, at + 12, 4);
   for (i = 0; i < members && list; i++)
   {
      /* Name, type */
      if (     !xc_turn(table, list + 8 * i, 4)
            || !xc_turn(table, list + 8 * i + 4, 4))
         return;
      xc_type(table, xc_little(table, list + 8 * i + 4, 4), depth + 1);
   }
}

static int xc_constant_table(xc_buffer_t *out, const uint32_t *tokens,
      size_t token_count, int is_vertex)
{
   size_t at = 1;
   size_t i;
   while (at < token_count)
   {
      uint32_t token  = tokens[at];
      unsigned opcode = token & 0xFFFF;
      size_t words;
      if (opcode == 0xFFFF)
         break;
      if (opcode != 0xFFFE)
      {
         at += 1 + ((token >> 24) & 0xF);
         continue;
      }
      words = (token >> 16) & 0x7FFF;
      if (words > token_count - at - 1)
         break;
      if (words >= 8 && tokens[at + 1] == 0x42415443u /* CTAB */)
      {
         xc_table_t table;
         unsigned constants, k;
         size_t list;
         unsigned char *raw;
         memset(&table, 0, sizeof(table));
         table.size   = (words - 1) * 4;
         raw          = (unsigned char*)malloc(table.size * 3);
         if (!raw)
            return 0;
         table.from   = raw;
         table.to     = raw + table.size;
         table.turned = raw + table.size * 2;
         memset(table.turned, 0, table.size);
         for (i = 0; i < table.size; i++)
            raw[i] = (unsigned char)(tokens[at + 2 + i / 4] >> (8 * (i & 3)));
         memcpy(table.to, table.from, table.size);
         /* Size, creator, version, constants, their list, flags, target */
         for (k = 0; k < 7; k++)
            xc_turn(&table, 4 * k, 4);
         constants = xc_little(&table, 12, 4);
         list      = xc_little(&table, 16, 4);
         for (k = 0; k < constants && !table.failed; k++)
         {
            size_t entry = list + 20 * (size_t)k;
            size_t values;
            unsigned registers, j;
            /* Name; register set, index and count, a reserved one; the
             * type; the default value */
            if (     !xc_turn(&table, entry, 4)
                  || !xc_turn(&table, entry + 4, 2)
                  || !xc_turn(&table, entry + 6, 2)
                  || !xc_turn(&table, entry + 8, 2)
                  || !xc_turn(&table, entry + 10, 2)
                  || !xc_turn(&table, entry + 12, 4)
                  || !xc_turn(&table, entry + 16, 4))
               break;
            xc_type(&table, xc_little(&table, entry + 12, 4), 0);
            registers = xc_little(&table, entry + 8, 2);
            values    = xc_little(&table, entry + 16, 4);
            /* Four words a register, whatever kind they are */
            for (j = 0; values && j < registers * 4; j++)
               if (!xc_turn(&table, values + 4 * (size_t)j, 4))
                  break;
         }
         if (!table.failed)
         {
            xc_put(out, (uint32_t)table.size);
            xc_reserve(out, table.size);
            if (!out->failed)
            {
               memcpy(out->bytes + out->size, table.to, table.size);
               out->size += table.size;
            }
         }
         i = (size_t)table.failed;
         free(raw);
         return !i;
      }
      at += 1 + words;
   }
   /* None in the bytecode: one without constants */
   {
      static const char creator[] = "xenos_shader";
      const char *target          = is_vertex ? "vs_3_0" : "ps_3_0";
      unsigned char text[24];
      memset(text, 0xAB, sizeof(text));
      memcpy(text, target, 7);
      memcpy(text + 7, creator, sizeof(creator));
      xc_put(out, 0x1C + sizeof(text));
      xc_put(out, 0x1C);
      xc_put(out, 0x1C + 7);
      xc_put(out, is_vertex ? 0xFFFE0300u : 0xFFFF0300u);
      xc_put(out, 0);
      xc_put(out, 0);
      xc_put(out, 0);
      xc_put(out, 0x1C);
      xc_reserve(out, sizeof(text));
      if (!out->failed)
      {
         memcpy(out->bytes + out->size, text, sizeof(text));
         out->size += sizeof(text);
      }
   }
   return 1;
}

static int xc_fail(char error[128], const char *what)
{
   sprintf(error, "%.120s", what);
   return 0;
}

int xenos_shader_container(const xenos_shader_t *shader,
      const uint32_t *tokens, size_t token_count,
      unsigned char **container, size_t *container_bytes, char error[128])
{
   xc_buffer_t out;
   unsigned i, j, components, order[XENOS_SHADER_MAX_LITERALS];
   unsigned loop_order[XENOS_SHADER_MAX_LOOPS];
   uint32_t loop_mask    = 0;
   uint32_t loop_pairs   = 0;
   unsigned exports      = 0;
   uint32_t blocks[2]    = { 0, 0 };
   size_t definitions_at = 0;
   size_t description_at, microcode_at;
   *container            = NULL;
   *container_bytes      = 0;
   error[0]              = 0;
   if (!shader || !shader->code || !shader->code_words)
      return xc_fail(error, "no translated shader");
   /* Colours 0 up to some number, as every shader looked at has them */
   if (!shader->is_vertex && (!shader->color_mask
            || (shader->color_mask & (shader->color_mask + 1))))
      return xc_fail(error,
            "a pixel shader has to write colour 0 and the ones after it");
   if (shader->is_vertex && !shader->writes_position)
      return xc_fail(error, "a vertex shader has to write its position");
   if (shader->register_count > 64 || shader->register_count == 0)
      return xc_fail(error, "register count out of range");
   memset(&out, 0, sizeof(out));
   for (i = 0; i < 9; i++)
      xc_put(&out, 0);
   if (!xc_constant_table(&out, tokens, token_count, (int)shader->is_vertex))
   {
      free(out.bytes);
      return xc_fail(error, "the bytecode's constant table is damaged");
   }

   /* The defined constants in the order of their registers */
   for (i = 0; i < shader->literal_count; i++)
   {
      unsigned at = i;
      while (at && shader->literals[order[at - 1]].constant_register
            > shader->literals[i].constant_register)
      {
         order[at] = order[at - 1];
         at--;
      }
      order[at] = i;
   }
   /* The loops' int constants the same way */
   for (i = 0; i < shader->loop_count; i++)
   {
      unsigned at = i;
      while (at && shader->loops[loop_order[at - 1]].constant_register
            > shader->loops[i].constant_register)
      {
         loop_order[at] = loop_order[at - 1];
         at--;
      }
      loop_order[at] = i;
      loop_mask     |= (uint32_t)1
         << (31 - (shader->loops[i].constant_register & 31));
   }
   /* The int constants its loops read, defined here or not, a bit for
    * every two of them, the last two in the lowest */
   for (i = 0; i < 32; i++)
      if (shader->loops_used & ((uint32_t)1 << i))
         loop_pairs |= (uint32_t)1 << ((31 - i) / 2);
   if (shader->literal_count || shader->loop_count)
   {
      definitions_at = out.size;
      /* Which fours of float registers are defined, the highest four
       * in the lowest bit; then the same for ints and bools, of which
       * there are none */
      for (i = 0; i < shader->literal_count; i++)
      {
         unsigned block = (shader->literals[i].constant_register & 0xFF) / 4;
         blocks[block >= 32] |= (uint32_t)1 << (31 - (block & 31));
      }
      xc_put(&out, blocks[0]);
      xc_put(&out, blocks[1]);
      xc_put(&out, loop_mask);
      xc_put(&out, 0);
      {
         size_t size_at = out.size;
         xc_put(&out, 0);
         for (i = 0; i < shader->literal_count; i = j)
         {
            unsigned first = shader->literals[order[i]].constant_register;
            for (j = i + 1; j < shader->literal_count
                  && shader->literals[order[j]].constant_register
                     == first + (j - i); j++)
               ;
            /* A pixel shader's registers follow the vertex shader's
             * 256; the count is in floats */
            xc_put(&out, ((uint32_t)(first + (shader->is_vertex ? 0 : 256))
                     << 16) | ((j - i) * 4));
            xc_put(&out, i * 16);
         }
         /* The end of the floats; the ints, each run of registers
          * with its values after it; the ends of the int and bool
          * lists */
         xc_put(&out, 0);
         for (i = 0; i < shader->loop_count; i = j)
         {
            unsigned first =
               shader->loops[loop_order[i]].constant_register;
            unsigned k;
            for (j = i + 1; j < shader->loop_count
                  && shader->loops[loop_order[j]].constant_register
                     == first + (j - i); j++)
               ;
            xc_put(&out, ((uint32_t)(8992 + 4 * first) << 16) | (j - i));
            for (k = i; k < j; k++)
               xc_put(&out, shader->loops[loop_order[k]].value);
         }
         xc_put(&out, 0);
         xc_put(&out, 0);
         if (!out.failed)
            xc_store(out.bytes + size_at, (uint32_t)(out.size - size_at - 4));
      }
   }

   description_at = out.size;
   components     = 0;
   {
      const xenos_shader_slot_t *slots = shader->is_vertex
         ? shader->outputs : shader->inputs;
      unsigned count                   = shader->is_vertex
         ? shader->output_count : shader->input_count;
      uint32_t held                    = 0;
      uint32_t others                  = 0;
      unsigned colors                  = 0;
      for (i = 0; i < count; i++)
      {
         unsigned mask = slots[i].mask ? slots[i].mask : 0xF;
         for (j = 0; j < 4; j++)
            components += (mask >> j) & 1;
         held |= (uint32_t)1 << i;
         if (slots[i].usage != XC_USAGE_COLOR)
            others |= (uint32_t)1 << i;
         else
            colors  = 1;
         exports += slots[i].export_count;
      }
      xc_put(&out, shader->literal_count * 16);
      xc_put(&out, (uint32_t)shader->code_words * 4);
      /* The highest register used, in the stage's own field. A vertex
       * shader: whether its position waits for fetches, whether it
       * says how large a point is, and its
       * interpolators less one. A pixel shader: twice its colours,
       * and one more with a depth */
      if (shader->is_vertex)
         xc_put(&out, (shader->register_count - 1)
               | (shader->position_after_fetch ? 0x10000u : 0)
               | (shader->writes_point_size ? 0x2000000u : 0)
               | ((uint32_t)(count ? count - 1 : 0) << 20));
      else
      {
         unsigned written = 0;
         for (i = 0; i < 4; i++)
            written += (shader->color_mask >> i) & 1;
         /* And whether a register is given the pixel's position */
         xc_put(&out, ((shader->register_count - 1) << 8)
               | (shader->reads_pixel_position ? 0x40000u : 0)
               | ((uint32_t)(written * 2 + (shader->writes_depth ? 1 : 0))
                  << 27));
      }
      /* How a pixel shader's interpolators are sampled: at pixel
       * centres, and at centroids as well once one is a colour */
      /* With the position's register above them, and that it is in
       * pixels */
      xc_put(&out, (shader->is_vertex || !count ? 0 : colors ? 8 : 4)
            | (shader->reads_pixel_position
               ? (shader->pixel_position_register << 8) | 2 : 0));
      xc_put(&out, loop_pairs | ((uint32_t)(shader->bools_used & 0xF) << 16));
      xc_put(&out, count | (count << 5) | ((uint32_t)components << 10));
      if (shader->is_vertex)
      {
         /* A one-entry list where there is anything to fetch */
         xc_put(&out, shader->input_count ? 1 : 0);
         xc_put(&out, shader->input_count);
         xc_put(&out, exports);
         if (shader->input_count)
            xc_put(&out, 0x290);
         /* Each fetch for Direct3D to fill in: where it is and what
          * of the vertex it is to bring */
         for (i = 0; i < shader->input_count; i++)
            xc_put(&out, shader->inputs[i].fetch_address
                  | ((uint32_t)shader->inputs[i].usage << 12)
                  | ((uint32_t)shader->inputs[i].usage_index << 16)
                  | ((uint32_t)(shader->input_count < 2 ? 0 : i == 0 ? 1
                        : i + 1 == shader->input_count ? 3 : 0) << 20));
      }
      else
      {
         xc_put(&out, (others << 16) | held);
         xc_put(&out, shader->color_mask
               | (shader->writes_depth ? 0x10 : 0)
               | (shader->kills ? 0x20 : 0));
      }
      for (i = 0; i < count; i++)
         xc_put(&out, slots[i].usage_index
               | ((uint32_t)slots[i].usage << 4)
               | ((uint32_t)slots[i].slot_register << 8)
               | ((uint32_t)(slots[i].mask ? slots[i].mask : 0xF) << 12)
               | ((uint32_t)(shader->is_vertex ? slots[i].export_first : 0)
                  << 16));
      /* The instructions that export each interpolator, the last of
       * each marked: Direct3D points them at the registers the pixel
       * shader bound with it reads */
      for (i = 0; shader->is_vertex && i < count; i++)
         for (j = 0; j < slots[i].export_count; j++)
            xc_put(&out, shader->export_addresses[slots[i].export_first + j]
                  | (j + 1 == slots[i].export_count ? 0x1000u : 0));
   }

   microcode_at = out.size;
   for (i = 0; i < shader->literal_count; i++)
   {
      uint32_t words[4];
      memcpy(words, shader->literals[order[i]].value, sizeof(words));
      for (j = 0; j < 4; j++)
         xc_put(&out, words[j]);
   }
   for (i = 0; i < shader->code_words; i++)
      xc_put(&out, shader->code[i]);
   if (out.failed)
   {
      free(out.bytes);
      return xc_fail(error, "out of memory");
   }
   xc_store(out.bytes, XC_MAGIC | (shader->is_vertex ? 1 : 0));
   xc_store(out.bytes + 4, (uint32_t)microcode_at);
   xc_store(out.bytes + 8, (uint32_t)(out.size - microcode_at));
   xc_store(out.bytes + 16, 36);
   xc_store(out.bytes + 20, (uint32_t)definitions_at);
   xc_store(out.bytes + 24, (uint32_t)description_at);
   *container       = out.bytes;
   *container_bytes = out.size;
   return 1;
}
