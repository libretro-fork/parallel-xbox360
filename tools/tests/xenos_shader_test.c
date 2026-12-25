/* Direct3D 9 programs through tools/xenos_shader, the microcode run
 * by Xenia's interpreter (xenos_shader_bridge.cc) and compared with
 * the same program worked out from the Direct3D 9 token stream here.
 * C89. With arguments, each is a compiled shader file to translate and
 * compare the same way. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../xenos_shader/xenos_shader.h"

int xenos_shader_bridge_run(const uint32_t *code, size_t words, int vertex,
      const float *constants, float *registers, const float *vertex_floats,
      unsigned vertex_float_count, float *exports, unsigned *export_masks);

#define CHECK(x) do { if (!(x)) { \
   fprintf(stderr, "xenos shader line %u\n", (unsigned)__LINE__); \
   exit(1); } } while (0)

enum
{
   OP_MOV = 1, OP_ADD, OP_SUB, OP_MAD, OP_MUL, OP_RCP, OP_RSQ, OP_DP3,
   OP_DP4, OP_MIN, OP_MAX, OP_SLT, OP_SGE, OP_EXP, OP_LOG,
   OP_LRP = 18, OP_FRC = 19, OP_DCL = 31, OP_POW = 32, OP_ABS = 35,
   OP_NRM = 36, OP_SINCOS = 37, OP_TEX = 66, OP_DEF = 81, OP_CMP = 88,
   OP_DP2ADD = 90
};
enum
{
   T_TEMP = 0, T_INPUT, T_CONST, T_TEXTURE, T_RASTOUT, T_ATTROUT, T_OUTPUT,
   T_COLOROUT = 8, T_SAMPLER = 10
};

/* What a Direct3D 9 program reads and writes */
typedef struct machine
{
   float temps[32][4];
   float inputs[16][4];
   float textures[8][4];
   float constants[256][4];
   float outputs[16][4];     /* o# or oT#, then oD# at 8 */
   float position[4];
   float colors[4][4];
   unsigned output_masks[16];
   unsigned position_mask;
   unsigned color_masks[4];
} machine_t;

static uint32_t rng_state = 0x2545F491u;
static uint32_t rng(void)
{
   rng_state ^= rng_state << 13;
   rng_state ^= rng_state >> 17;
   rng_state ^= rng_state << 5;
   return rng_state;
}
static float rng_float(float low, float high)
{
   return low + (high - low) * (float)(rng() & 0xFFFF) / 65535.0f;
}

static uint32_t reg_type(unsigned type)
{
   return 0x80000000u | ((uint32_t)(type & 7) << 28)
      | ((uint32_t)(type >> 3) << 11);
}
static uint32_t dst(unsigned type, unsigned index, unsigned mask,
      unsigned saturate)
{
   return reg_type(type) | index | ((uint32_t)mask << 16)
      | ((uint32_t)saturate << 20);
}
static uint32_t src(unsigned type, unsigned index, unsigned swizzle,
      unsigned modifier)
{
   return reg_type(type) | index | ((uint32_t)swizzle << 16)
      | ((uint32_t)modifier << 24);
}
#define SWZ(x, y, z, w) ((x) | ((y) << 2) | ((z) << 4) | ((w) << 6))
#define XYZW SWZ(0, 1, 2, 3)

static float *machine_register(machine_t *m, int vertex, unsigned major,
      unsigned type, unsigned index, unsigned **mask)
{
   static unsigned unused;
   *mask = &unused;
   switch (type)
   {
      case T_TEMP:
         return m->temps[index];
      case T_INPUT:
         return m->inputs[index];
      case T_CONST:
         return m->constants[index];
      case T_TEXTURE:
         return m->textures[index];
      case T_RASTOUT:
         *mask = &m->position_mask;
         return m->position;
      case T_ATTROUT:
         *mask = &m->output_masks[8 + index];
         return m->outputs[8 + index];
      case T_OUTPUT:
         *mask = &m->output_masks[index];
         return m->outputs[index];
      case T_COLOROUT:
         *mask = &m->color_masks[index];
         return m->colors[index];
      default:
         break;
   }
   (void)vertex;
   (void)major;
   CHECK(0);
   return NULL;
}

static void machine_read(machine_t *m, int vertex, unsigned major,
      uint32_t token, float out[4])
{
   unsigned i, *mask;
   unsigned type     = ((token >> 28) & 7) | ((token >> 8) & 0x18);
   unsigned modifier = (token >> 24) & 0xF;
   const float *from = machine_register(m, vertex, major, type,
         token & 0x7FF, &mask);
   for (i = 0; i < 4; i++)
   {
      float value = from[(token >> (16 + 2 * i)) & 3];
      if (modifier == 11 || modifier == 12)
         value = (float)fabs(value);
      if (modifier == 1 || modifier == 12)
         value = -value;
      out[i] = value;
   }
}

/* The program as Direct3D 9 defines it; a texture reads as zero, which
 * is what the interpreter on the other side gives a fetch. */
static void machine_run(machine_t *m, const uint32_t *tokens)
{
   size_t at      = 1;
   int vertex     = (tokens[0] >> 16) == 0xFFFE;
   unsigned major = (tokens[0] >> 8) & 0xFF;
   for (;;)
   {
      float a[4], b[4], c[4], r[4];
      unsigned i, *mask;
      float *to;
      uint32_t token   = tokens[at];
      unsigned opcode  = token & 0xFFFF;
      unsigned length  = (token >> 24) & 0xF;
      const uint32_t *p = &tokens[at + 1];
      if (opcode == 0xFFFF)
         break;
      if (opcode == 0xFFFE)
      {
         at += 1 + ((token >> 16) & 0x7FFF);
         continue;
      }
      at += 1 + length;
      if (opcode == OP_DCL)
         continue;
      if (opcode == OP_DEF)
      {
         memcpy(m->constants[p[0] & 0x7FF], &p[1], 16);
         continue;
      }
      memset(a, 0, sizeof(a));
      memset(b, 0, sizeof(b));
      memset(c, 0, sizeof(c));
      if (length >= 2)
         machine_read(m, vertex, major, p[1], a);
      if (length >= 3 && opcode != OP_TEX)
         machine_read(m, vertex, major, p[2], b);
      if (length >= 4)
         machine_read(m, vertex, major, p[3], c);
      for (i = 0; i < 4; i++)
         switch (opcode)
         {
            case OP_MOV: r[i] = a[i]; break;
            case OP_ADD: r[i] = a[i] + b[i]; break;
            case OP_SUB: r[i] = a[i] - b[i]; break;
            case OP_MAD: r[i] = a[i] * b[i] + c[i]; break;
            case OP_MUL: r[i] = a[i] * b[i]; break;
            case OP_RCP: r[i] = 1.0f / a[0]; break;
            case OP_RSQ: r[i] = 1.0f / (float)sqrt(fabs(a[0])); break;
            case OP_DP3: r[i] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; break;
            case OP_DP4:
               r[i] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
               break;
            case OP_MIN: r[i] = a[i] < b[i] ? a[i] : b[i]; break;
            case OP_MAX: r[i] = a[i] >= b[i] ? a[i] : b[i]; break;
            case OP_SLT: r[i] = a[i] < b[i] ? 1.0f : 0.0f; break;
            case OP_SGE: r[i] = a[i] >= b[i] ? 1.0f : 0.0f; break;
            case OP_EXP: r[i] = (float)pow(2.0, a[0]); break;
            case OP_LOG: r[i] = (float)(log(fabs(a[0])) / log(2.0)); break;
            case OP_LRP: r[i] = a[i] * (b[i] - c[i]) + c[i]; break;
            case OP_FRC: r[i] = a[i] - (float)floor(a[i]); break;
            case OP_POW: r[i] = (float)pow(fabs(a[0]), b[0]); break;
            case OP_ABS: r[i] = (float)fabs(a[i]); break;
            case OP_NRM:
               r[i] = a[i] / (float)sqrt(a[0] * a[0] + a[1] * a[1]
                     + a[2] * a[2]);
               break;
            case OP_SINCOS:
               r[i] = i ? (float)sin(a[0]) : (float)cos(a[0]);
               break;
            case OP_TEX: r[i] = 0.0f; break;
            case OP_CMP: r[i] = a[i] >= 0.0f ? b[i] : c[i]; break;
            case OP_DP2ADD: r[i] = a[0] * b[0] + a[1] * b[1] + c[0]; break;
            default: CHECK(0);
         }
      to = machine_register(m, vertex, major,
            ((p[0] >> 28) & 7) | ((p[0] >> 8) & 0x18), p[0] & 0x7FF, &mask);
      for (i = 0; i < 4; i++)
         if (p[0] & (0x10000u << i))
         {
            float value = r[i];
            if (p[0] & (1u << 20))
               value = value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
            to[i] = value;
            *mask |= 1u << i;
         }
   }
}

static unsigned compared, programs;
/* Set while a file is compared: a difference is counted, not fatal */
static int lenient;
static unsigned differences;

static void compare(const char *what, unsigned which, const float *wanted,
      const float *got, unsigned wanted_mask, unsigned got_mask)
{
   unsigned i;
   if (wanted_mask != got_mask)
   {
      fprintf(stderr, "%s %u: written %x, wanted %x\n", what, which,
            got_mask, wanted_mask);
      exit(1);
   }
   for (i = 0; i < 4; i++)
      if (wanted_mask & (1u << i))
      {
         float limit = 2e-3f * (1.0f + (float)fabs(wanted[i]));
         /* Out of range on either side says nothing about the other */
         if (wanted[i] != wanted[i] || fabs(wanted[i]) > 1e6f)
            continue;
         if (!(fabs(wanted[i] - got[i]) <= limit))
         {
            if (lenient)
            {
               if (!differences++)
                  printf("        %s %u.%c: %g, wanted %g\n", what, which,
                        "xyzw"[i], got[i], wanted[i]);
               continue;
            }
            fprintf(stderr, "%s %u.%c: %g, wanted %g\n", what, which,
                  "xyzw"[i], got[i], wanted[i]);
            exit(1);
         }
         compared++;
      }
}

/* Where the Direct3D 9 program keeps the input or output of @usage:
 * by its declaration, or by the register's kind where a shader model 2
 * stage has none. NULL if it has no such register. */
static float *machine_slot(machine_t *m, const uint32_t *tokens, int output,
      unsigned usage, unsigned usage_index, unsigned **mask)
{
   size_t at      = 1;
   int vertex     = (tokens[0] >> 16) == 0xFFFE;
   unsigned major = (tokens[0] >> 8) & 0xFF;
   if (output && major < 3)
   {
      if (usage == XENOS_SHADER_USAGE_POSITION)
         return machine_register(m, vertex, major, T_RASTOUT, 0, mask);
      return machine_register(m, vertex, major,
            usage == XENOS_SHADER_USAGE_COLOR ? T_ATTROUT : T_OUTPUT,
            usage_index, mask);
   }
   if (!output && !vertex && major < 3)
      return machine_register(m, vertex, major,
            usage == XENOS_SHADER_USAGE_COLOR ? T_INPUT : T_TEXTURE,
            usage_index, mask);
   for (;;)
   {
      uint32_t token  = tokens[at];
      unsigned opcode = token & 0xFFFF;
      if (opcode == 0xFFFF)
         break;
      if (opcode == 0xFFFE)
      {
         at += 1 + ((token >> 16) & 0x7FFF);
         continue;
      }
      if (opcode == OP_DCL)
      {
         uint32_t what = tokens[at + 1];
         uint32_t reg  = tokens[at + 2];
         unsigned type = ((reg >> 28) & 7) | ((reg >> 8) & 0x18);
         if (     type == (output ? T_OUTPUT : T_INPUT)
               && (what & 0x1F) == usage
               && ((what >> 16) & 0xF) == usage_index)
            return machine_register(m, vertex, major, type, reg & 0x7FF,
                  mask);
      }
      at += 1 + ((token >> 24) & 0xF);
   }
   return NULL;
}

/* @tokens translated and run on both sides, from the same inputs. */
static void run_both(const uint32_t *tokens, size_t count, const char *name)
{
   static machine_t m;
   static float registers[64][4], constants[256][4], exports[64][4];
   static float vertex_floats[64];
   static unsigned export_masks[64];
   xenos_shader_t shader;
   unsigned i, j, *mask;
   const float *value;
   if (!xenos_shader_from_d3d9(tokens, count, &shader))
   {
      fprintf(stderr, "%s: %s\n", name, shader.error);
      exit(1);
   }
   CHECK(shader.code_words % 3 == 0 && shader.register_count <= 64);
   memset(&m, 0, sizeof(m));
   memset(registers, 0, sizeof(registers));
   memset(exports, 0, sizeof(exports));
   memset(export_masks, 0, sizeof(export_masks));
   for (i = 0; i < 256; i++)
      for (j = 0; j < 4; j++)
         /* The last eight are of a size safe to divide by */
         constants[i][j] = m.constants[i][j] = i >= 248
            ? rng_float(0.5f, 2.0f) : rng_float(-2.0f, 2.0f);
   for (i = 0; i < shader.literal_count; i++)
      memcpy(constants[shader.literals[i].constant_register],
            shader.literals[i].value, 16);
   for (i = 0; i < 16; i++)
      for (j = 0; j < 4; j++)
      {
         m.inputs[i][j] = i >= 2 ? rng_float(0.5f, 2.0f)
            : rng_float(-2.0f, 2.0f);
         if (i < 8)
            m.textures[i][j] = rng_float(-2.0f, 2.0f);
      }
   /* Each input where the translation says it is read from */
   for (i = 0; i < shader.input_count; i++)
   {
      const xenos_shader_slot_t *slot = &shader.inputs[i];
      value = machine_slot(&m, tokens, 0, slot->usage, slot->usage_index,
            &mask);
      CHECK(value);
      if (shader.is_vertex)
      {
         CHECK(slot->fetch_address * 3u + 3 <= shader.code_words);
         memcpy(&vertex_floats[i * 4], value, 16);
      }
      else
         memcpy(registers[slot->slot_register], value, 16);
   }
   CHECK(xenos_shader_bridge_run(shader.code, shader.code_words,
            (int)shader.is_vertex, &constants[0][0], &registers[0][0],
            vertex_floats, shader.input_count * 4, &exports[0][0],
            export_masks));
   machine_run(&m, tokens);
   if (shader.is_vertex)
   {
      value = machine_slot(&m, tokens, 1, XENOS_SHADER_USAGE_POSITION, 0,
            &mask);
      CHECK(shader.writes_position == (value && *mask));
      if (value)
         compare(name, 62, value, exports[62], *mask, export_masks[62]);
      for (i = 0; i < shader.output_count; i++)
      {
         const xenos_shader_slot_t *slot = &shader.outputs[i];
         value = machine_slot(&m, tokens, 1, slot->usage,
               slot->usage_index, &mask);
         CHECK(value);
         compare(name, slot->slot_register, value,
               exports[slot->slot_register], *mask,
               export_masks[slot->slot_register]);
      }
   }
   else
      for (i = 0; i < 4; i++)
      {
         compare(name, i, m.colors[i], exports[i], m.color_masks[i],
               export_masks[i]);
         CHECK(((shader.color_mask >> i) & 1) == (m.color_masks[i] != 0));
      }
   xenos_shader_free(&shader);
   programs++;
}

static uint32_t program[1024];
static size_t program_length;

static void emit(uint32_t token)
{
   CHECK(program_length < sizeof(program) / sizeof(program[0]));
   program[program_length++] = token;
}
static void op(unsigned opcode, unsigned parameters)
{
   emit(opcode | ((uint32_t)parameters << 24));
}

/* A source that both sides read the same bits of: an input or a
 * constant; @safe keeps to those that are 0.5 to 2. */
static uint32_t exact_source(int vertex, unsigned major, int safe,
      int replicate)
{
   unsigned swizzle  = replicate ? (rng() & 3) * 0x55 : rng() & 0xFF;
   unsigned modifier = rng() % 4 == 0 ? 1 : 0;
   (void)vertex;
   (void)major;
   /* The zeros and ones a comparison turns on */
   if (!safe && rng() % 6 == 0)
      return src(T_CONST, 242, swizzle, modifier);
   if (rng() & 1)
      return src(T_CONST, safe ? 248 + rng() % 8 : rng() % 248, swizzle,
            modifier);
   return src(T_INPUT, safe ? 2 + rng() % 2 : rng() % 4, swizzle, modifier);
}

/* Any source: what has been computed as well, read with any swizzle,
 * negated or by its absolute value. */
static uint32_t any_source(unsigned temps)
{
   static const unsigned char modifiers[] = { 0, 0, 0, 1, 11, 12 };
   unsigned modifier = modifiers[rng() % 6];
   unsigned kind     = rng() % 4;
   if (kind == 0)
      return src(T_CONST, rng() % 256, rng() & 0xFF, modifier);
   if (kind == 1)
      return src(T_INPUT, rng() % 4, rng() & 0xFF, modifier);
   return src(T_TEMP, rng() % temps, rng() & 0xFF, modifier);
}

/* A random straight-line program of @length instructions. What decides
 * between two answers (comparisons, fractions) or can leave the range
 * of a float (divisions, logarithms, powers) reads inputs and
 * constants alone, so that both sides start from the same bits. */
static void random_program(int vertex, unsigned major, unsigned length)
{
   static const unsigned char any[] = {
      OP_MOV, OP_ADD, OP_SUB, OP_MAD, OP_MUL, OP_DP3, OP_DP4, OP_MIN,
      OP_MAX, OP_LRP, OP_ABS, OP_DP2ADD, OP_SINCOS };
   static const unsigned char exact[] = {
      OP_SLT, OP_SGE, OP_FRC, OP_CMP, OP_RCP, OP_RSQ, OP_EXP, OP_LOG,
      OP_POW, OP_NRM };
   const unsigned temps = 6;
   unsigned i;
   program_length = 0;
   emit((vertex ? 0xFFFE0000u : 0xFFFF0000u) | (major << 8));
   for (i = 0; i < 4; i++)
   {
      op(OP_DCL, 2);
      emit(0x80000000u | 5 | (i << 16));        /* texcoord i */
      emit(dst(T_INPUT, i, 0xF, 0));
   }
   if (vertex && major >= 3)
      for (i = 0; i < 4; i++)
      {
         op(OP_DCL, 2);
         /* o0 the position, then texcoord 1 to 3 */
         emit(0x80000000u | (i ? 5 : 0) | (i << 16));
         emit(dst(T_OUTPUT, i, 0xF, 0));
      }
   /* Constants of its own: two of any value, and c242 of the values
    * comparisons turn on */
   for (i = 0; i < 3; i++)
   {
      float value[4];
      unsigned j;
      for (j = 0; j < 4; j++)
         value[j] = i < 2 ? rng_float(-1.0f, 1.0f)
            : j < 2 ? 0.0f : j == 2 ? 1.0f : -1.0f;
      op(OP_DEF, 5);
      emit(dst(T_CONST, 240 + i, 0xF, 0));
      for (j = 0; j < 4; j++)
      {
         uint32_t bits;
         memcpy(&bits, &value[j], 4);
         emit(bits);
      }
   }
   /* Every temporary starts from something */
   for (i = 0; i < temps; i++)
   {
      op(OP_MOV, 2);
      emit(dst(T_TEMP, i, 0xF, 0));
      emit(exact_source(vertex, major, 0, 0));
   }
   for (i = 0; i < length; i++)
   {
      unsigned mask     = 1 + rng() % 15;
      unsigned saturate = rng() % 5 == 0;
      uint32_t target   = dst(T_TEMP, rng() % temps, mask, saturate);
      if (rng() % 3)
      {
         unsigned opcode = any[rng() % sizeof(any)];
         unsigned count  = opcode == OP_MAD || opcode == OP_LRP
            || opcode == OP_DP2ADD ? 3
            : opcode == OP_MOV || opcode == OP_ABS
            || opcode == OP_SINCOS ? 1 : 2;
         unsigned j;
         if (opcode == OP_SINCOS)
         {
            /* .x the cosine, .y the sine, of something small */
            op(opcode, 2);
            emit(dst(T_TEMP, rng() % temps, 1 + rng() % 3, 0));
            emit(exact_source(vertex, major, 0, 1));
            continue;
         }
         op(opcode, 1 + count);
         emit(target);
         for (j = 0; j < count; j++)
         {
            uint32_t source = any_source(temps);
            if (opcode == OP_DP2ADD && j == 2)
               source = (source & ~0x00FF0000u)
                  | ((uint32_t)((rng() & 3) * 0x55) << 16);
            emit(source);
         }
      }
      else
      {
         unsigned opcode = exact[rng() % sizeof(exact)];
         int safe        = opcode == OP_RCP || opcode == OP_RSQ
            || opcode == OP_LOG || opcode == OP_POW || opcode == OP_NRM;
         int replicate   = safe && opcode != OP_NRM;
         unsigned count  = opcode == OP_CMP ? 3
            : opcode == OP_SLT || opcode == OP_SGE || opcode == OP_POW
            ? 2 : 1;
         unsigned j;
         if (opcode == OP_EXP)
            replicate = 1;
         op(opcode, 1 + count);
         emit(target);
         for (j = 0; j < count; j++)
            emit(exact_source(vertex, major, safe, replicate));
      }
   }
   /* Out through every kind of output the stage has */
   if (vertex)
   {
      for (i = 0; i < 4; i++)
      {
         op(OP_MOV, 2);
         if (major >= 3)
            emit(dst(T_OUTPUT, i, i == 2 ? 0x3 : 0xF, 0));
         else if (i == 0)
            emit(dst(T_RASTOUT, 0, 0xF, 0));
         else if (i == 3)
            emit(dst(T_ATTROUT, 0, 0xF, 1));
         else
            emit(dst(T_OUTPUT, i, 0xF, 0));
         emit(src(T_TEMP, i, XYZW, 0));
      }
   }
   else
   {
      op(OP_MOV, 2);
      emit(dst(T_COLOROUT, 0, 0xF, 0));
      emit(src(T_TEMP, rng() % temps, XYZW, 0));
   }
   emit(0x0000FFFF);
}

/* What a texture fetch has to say: which register, which components
 * of it, which sampler, and that a pixel shader's waits for nothing. */
static void texture_program(void)
{
   xenos_shader_t shader;
   unsigned i, fetches = 0;
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0x3, 0));
   op(OP_DCL, 2); emit(0x80010005u); emit(dst(T_INPUT, 1, 0xF, 0));
   op(OP_DCL, 2); emit(0x90000000u); emit(dst(T_SAMPLER, 3, 0xF, 0));
   op(OP_TEX, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, SWZ(1, 0, 2, 3), 0));
   emit(src(T_SAMPLER, 3, XYZW, 0));
   op(OP_MUL, 3);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_INPUT, 1, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.is_vertex && shader.sampler_mask == 8);
   CHECK(shader.input_count == 2);
   CHECK(shader.inputs[0].usage == XENOS_SHADER_USAGE_TEXCOORD);
   CHECK(shader.inputs[1].usage == XENOS_SHADER_USAGE_TEXCOORD);
   CHECK(shader.inputs[1].usage_index == 1);
   /* exec the fetch, alloc the colour, exece the multiply: two pairs
    * of control flow in front of the two instructions */
   CHECK(shader.code_words == 12);
   CHECK((shader.code[0] & 0xFFF) == 2 && ((shader.code[0] >> 12) & 7) == 1);
   CHECK(((shader.code[0] >> 16) & 0xF) == 1);
   CHECK(((shader.code[1] >> 12) & 0xF) == 1);
   CHECK((shader.code[2] >> 28) == 12 && ((shader.code[2] >> 25) & 3) == 2);
   /* The multiply waits for what the fetch brings */
   CHECK((shader.code[3] & 0xFFF) == 3 && ((shader.code[3] >> 12) & 7) == 1);
   CHECK(((shader.code[3] >> 16) & 0xF) == 2);
   CHECK(((shader.code[4] >> 12) & 0xF) == 2);
   for (i = 6; i < shader.code_words; i += 3)
      if (i == 6)
      {
         uint32_t fetch = shader.code[i];
         CHECK((fetch & 0x1F) == 1);
         CHECK(((fetch >> 5) & 0x3F) == shader.inputs[0].slot_register);
         CHECK(((fetch >> 20) & 0x1F) == 3);
         CHECK(((fetch >> 26) & 3) == 1 && ((fetch >> 28) & 3) == 0);
         CHECK(((shader.code[i + 2] >> 14) & 3) == 1);
         fetches++;
      }
   CHECK(fetches == 1);
   xenos_shader_free(&shader);
   run_both(program, program_length, "texture");
}

/* What is not translated is refused, and says what it was. */
static void refused_program(void)
{
   xenos_shader_t shader;
   program_length = 0;
   emit(0xFFFF0300);
   op(38, 1);                                   /* rep i0 */
   emit(0xF0000800u);
   emit(0x0000FFFF);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "not translated"));
   program[0] = 0xFFFF0101;
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && shader.error[0]);
}

/* A compiled shader file: translated, then both sides run from eight
 * sets of inputs. Their constants are whatever the test draws, so a
 * difference here is to be looked at, not a failure by itself. */
static void file_program(const char *path)
{
   static uint32_t tokens[16384];
   xenos_shader_t shader;
   size_t count;
   unsigned i, before;
   FILE *file = fopen(path, "rb");
   CHECK(file);
   count = fread(tokens, 4, sizeof(tokens) / 4, file);
   fclose(file);
   if (!xenos_shader_from_d3d9(tokens, count, &shader))
   {
      printf("refused %s: %s\n", path, shader.error);
      return;
   }
   xenos_shader_free(&shader);
   lenient     = 1;
   differences = 0;
   before      = compared;
   for (i = 0; i < 8; i++)
      run_both(tokens, count, path);
   lenient     = 0;
   printf("%s %s: %u components the same, %u not\n",
         differences ? "differs" : "same   ", path, compared - before,
         differences);
}

int main(int argc, char **argv)
{
   unsigned i;
   if (argc > 1)
   {
      for (i = 1; i < (unsigned)argc; i++)
         file_program(argv[i]);
      return 0;
   }
   for (i = 0; i < 400; i++)
   {
      int vertex     = (int)(i & 1);
      unsigned major = 2 + ((i >> 1) & 1);
      random_program(vertex, major, 4 + rng() % 28);
      run_both(program, program_length,
            vertex ? "vertex program" : "pixel program");
   }
   texture_program();
   refused_program();
   printf("PASS: %u Direct3D 9 programs, %u components the same from "
         "Xenia's interpreter\n", programs, compared);
   return 0;
}
