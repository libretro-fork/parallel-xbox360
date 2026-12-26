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
      unsigned vertex_float_count, float *exports, unsigned *export_masks,
      const uint32_t *loops, const uint32_t *bools);

#define CHECK(x) do { if (!(x)) { \
   fprintf(stderr, "xenos shader line %u\n", (unsigned)__LINE__); \
   exit(1); } } while (0)

enum
{
   OP_MOV = 1, OP_ADD, OP_SUB, OP_MAD, OP_MUL, OP_RCP, OP_RSQ, OP_DP3,
   OP_DP4, OP_MIN, OP_MAX, OP_SLT, OP_SGE, OP_EXP, OP_LOG,
   OP_LRP = 18, OP_FRC = 19, OP_DCL = 31, OP_POW = 32, OP_ABS = 35,
   OP_NRM = 36, OP_SINCOS = 37, OP_REP = 38, OP_ENDREP = 39, OP_IF = 40,
   OP_LOOP = 27, OP_ENDLOOP = 29, OP_BREAK = 44, OP_BREAKC = 45,
   OP_SETP = 94, OP_BREAKP = 96, OP_DEFB = 47,
   OP_CALL = 25, OP_CALLNZ = 26, OP_RET = 28, OP_LABEL = 30,
   OP_TEXLDD = 93, OP_TEXKILL = 65, OP_IFC = 41,
   OP_ELSE = 42, OP_ENDIF = 43, OP_MOVA = 46, OP_DEFI = 48, OP_TEX = 66, OP_TEXLDL = 95,
   OP_DEF = 81, OP_CMP = 88, OP_DP2ADD = 90, OP_DSX = 91, OP_DSY = 92
};
enum
{
   T_TEMP = 0, T_INPUT, T_CONST, T_TEXTURE, T_RASTOUT, T_ATTROUT, T_OUTPUT,
   T_CONSTINT, T_COLOROUT = 8, T_DEPTHOUT, T_SAMPLER = 10, T_CONSTBOOL = 14, T_LOOPCOUNT = 15,
   T_MISC = 17, T_LABEL = 18, T_PREDICATE = 19,
   T_ADDRESS = 3              /* a0, where a vertex shader has no t# */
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
   float fog[4], point[4];    /* oFog and oPts: x alone counts */
   float colors[4][4];
   float depth[4];            /* oDepth: x alone counts */
   unsigned output_masks[16];
   unsigned position_mask;
   unsigned fog_mask, point_mask;
   unsigned color_masks[4];
   unsigned depth_mask;
   uint32_t ints[16];         /* turns, start and step, a byte each */
   int counter;               /* aL */
   int address[4];
   unsigned bools;            /* a bit each */
   int predicate[4];          /* p0 */
   int killed;
   float pixel[4];            /* vPos */
   float face[4];             /* vFace */
} machine_t;

typedef struct parameter
{
   uint32_t token;
   uint32_t relative;
   int has_relative;
} parameter_t;

static unsigned parameters_of(unsigned major, const uint32_t *p,
      unsigned length, parameter_t *made)
{
   unsigned used  = 0;
   unsigned count = 0;
   while (used < length && count < 5)
   {
      made[count].token        = p[used++];
      made[count].relative     = 0;
      made[count].has_relative = 0;
      if ((made[count].token & (1u << 13)) && major >= 2)
      {
         made[count].relative     = p[used++];
         made[count].has_relative = 1;
      }
      count++;
   }
   return count;
}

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
      case T_MISC:
         return index ? m->face : m->pixel;
      case T_RASTOUT:
         *mask = index == 0 ? &m->position_mask : index == 1 ? &m->fog_mask
            : &m->point_mask;
         return index == 0 ? m->position : index == 1 ? m->fog : m->point;
      case T_ATTROUT:
         *mask = &m->output_masks[8 + index];
         return m->outputs[8 + index];
      case T_OUTPUT:
         *mask = &m->output_masks[index];
         return m->outputs[index];
      case T_COLOROUT:
         *mask = &m->color_masks[index];
         return m->colors[index];
      case T_DEPTHOUT:
         *mask = &m->depth_mask;
         return m->depth;
      default:
         break;
   }
   (void)vertex;
   (void)major;
   CHECK(0);
   return NULL;
}

static void machine_read(machine_t *m, int vertex, unsigned major,
      const parameter_t *parameter, float out[4])
{
   unsigned i, *mask;
   uint32_t token    = parameter->token;
   unsigned type     = ((token >> 28) & 7) | ((token >> 8) & 0x18);
   unsigned modifier = (token >> 24) & 0xF;
   int index         = (int)(token & 0x7FF);
   const float *from;
   if (parameter->has_relative)
      index += (parameter->relative & 0x1800) ? m->counter
         : m->address[(parameter->relative >> 16) & 3];
   CHECK(index >= 0 && index < 256);
   from = machine_register(m, vertex, major, type, (unsigned)index, &mask);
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

static int machine_compares(unsigned how, float a, float b)
{
   switch (how)
   {
      case 1: return a > b;
      case 2: return a == b;
      case 3: return a >= b;
      case 4: return a < b;
      case 5: return a != b;
      default: break;
   }
   return a <= b;
}

/* @component of p0 as @token has it, with its swizzle and its not */
static int machine_predicate(const machine_t *m, uint32_t token,
      unsigned component)
{
   int set = m->predicate[(token >> (16 + 2 * component)) & 3];
   CHECK((((token >> 28) & 7) | ((token >> 8) & 0x18)) == T_PREDICATE);
   return ((token >> 24) & 15) == 13 ? !set : set;
}

/* What an if or a call asks: a bool, or a component of p0 */
static int machine_asks(const machine_t *m, uint32_t token)
{
   int set;
   if ((((token >> 28) & 7) | ((token >> 8) & 0x18)) == T_PREDICATE)
      return machine_predicate(m, token, 0);
   CHECK((((token >> 28) & 7) | ((token >> 8) & 0x18)) == T_CONSTBOOL);
   set = (m->bools >> (token & 15)) & 1;
   return ((token >> 24) & 15) == 13 ? !set : set;
}

/* From inside an if or a rep at @at, to after what closes it: an
 * else (when @to_else) or endif, or an endrep. */
static size_t machine_skip(const uint32_t *tokens, size_t at,
      unsigned opens, unsigned closes, int to_else)
{
   unsigned nested = 0;
   for (;;)
   {
      uint32_t token  = tokens[at];
      unsigned opcode = token & 0xFFFF;
      CHECK(opcode != 0xFFFF);
      if (opcode == 0xFFFE)
      {
         at += 1 + ((token >> 16) & 0x7FFF);
         continue;
      }
      at += 1 + ((token >> 24) & 0xF);
      if (     opcode == opens || (opens == OP_IFC && opcode == OP_IF)
            || (opens == OP_REP && opcode == OP_LOOP))
         nested++;
      else if (opcode == closes
            || (closes == OP_ENDREP && opcode == OP_ENDLOOP))
      {
         if (!nested)
            return at;
         nested--;
      }
      else if (opcode == OP_ELSE && to_else && !nested)
         return at;
   }
}

/* The kind of a sampler, by its declaration: 2, a cube 3, a volume 4 */
static unsigned machine_sampler(const uint32_t *tokens, unsigned index)
{
   size_t at = 1;
   while ((tokens[at] & 0xFFFF) != 0xFFFF)
   {
      uint32_t token = tokens[at];
      if ((token & 0xFFFF) == 0xFFFE)
      {
         at += 1 + ((token >> 16) & 0x7FFF);
         continue;
      }
      if (     (token & 0xFFFF) == OP_DCL
            && (tokens[at + 2] & 0x70001800u) == ((uint32_t)(T_SAMPLER & 7)
               << 28 | (uint32_t)(T_SAMPLER >> 3) << 11)
            && (tokens[at + 2] & 0x7FF) == index)
         return (tokens[at + 1] >> 27) & 15;
      at += 1 + ((token >> 24) & 0xF);
   }
   return 2;
}

/* There are no textures here, and the interpreter on the other side has
 * none: a fetch gives what it was asked instead, on both sides
 * (fetches_as_sums). Its coordinates, the first again in the fourth
 * place and in the third where there are but two; with a level or a bias
 * that added to each; and with gradients the one times the other. A
 * cube's are the place on its face and which that is. */
static void machine_fetch(unsigned kind, unsigned how, const float *at,
      const float *across, const float *down, float *to)
{
   float x = at[0], y = at[1], z = at[2];
   unsigned i;
   if (how == 1)
   {
      x /= at[3];
      y /= at[3];
      z /= at[3];
   }
   to[0] = x;
   to[1] = y;
   to[2] = kind == 2 ? x : z;
   if (kind == 3)
   {
      float ax = (float)fabs(x), ay = (float)fabs(y), az = (float)fabs(z);
      float s, t, major;
      if (az >= ax && az >= ay)
      {
         s     = z < 0.0f ? -x : x;
         t     = -y;
         major = az;
         to[2] = z < 0.0f ? 5.0f : 4.0f;
      }
      else if (ay >= ax)
      {
         s     = x;
         t     = y < 0.0f ? -z : z;
         major = ay;
         to[2] = y < 0.0f ? 3.0f : 2.0f;
      }
      else
      {
         s     = x < 0.0f ? z : -z;
         t     = -y;
         major = ax;
         to[2] = x < 0.0f ? 1.0f : 0.0f;
      }
      to[0] = s / (2.0f * major) + 1.5f;
      to[1] = t / (2.0f * major) + 1.5f;
   }
   to[3] = to[0];
   for (i = 0; i < 4; i++)
      if (how == 2 || how == 3)
         to[i] += at[3];
      else if (how == 4)
         to[i] += across[i == 3 || (i == 2 && kind == 2) ? 0 : i]
            * down[i == 3 || (i == 2 && kind == 2) ? 0 : i];
}

/* A number for each copy of a program whose results are a last bit off
 * here and there; 0 for the program as it is */
static uint32_t nudge;

static float nudged(float value)
{
   union { float f; uint32_t u; } bits;
   bits.f = value;
   nudge ^= nudge << 13;
   nudge ^= nudge >> 17;
   nudge ^= nudge << 5;
   /* What is whole is meant to be */
   if (!(fabs(value) < 1e30) || value == (float)floor(value))
      return value;
   bits.u += nudge % 3;
   bits.u -= 1;
   return bits.f;
}

/* The program as Direct3D 9 defines it, but for its textures
 * (machine_fetch); a derivative is what it was taken of. */
static void machine_run(machine_t *m, const uint32_t *tokens)
{
   size_t at      = 1;
   int vertex     = (tokens[0] >> 16) == 0xFFFE;
   unsigned major = (tokens[0] >> 8) & 0xFF;
   size_t loop_start[4];
   uint32_t loop_left[4];
   int loop_step[4], loop_outer[4], loop_counts[4];
   unsigned long_ints = 0;
   unsigned loops = 0;
   size_t returns[8];
   unsigned calls = 0;
   for (;;)
   {
      float a[4], b[4], c[4], r[4], fetched[4];
      unsigned i, *mask, count;
      float *to;
      parameter_t q[5];
      uint32_t by      = 0;
      uint32_t shorter[8];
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
      if (opcode == OP_DEFB)
      {
         m->bools = (m->bools & ~(1u << (p[0] & 15)))
            | (p[1] ? 1u << (p[0] & 15) : 0);
         continue;
      }
      if (opcode == OP_DEFI)
      {
         /* As many turns as it says, for a rep of more than a byte */
         m->ints[p[0] & 15] = p[1] > 255 ? p[1]
            : p[1] | ((p[2] & 0xFF) << 8) | ((p[3] & 0xFF) << 16);
         if (p[1] > 255)
            long_ints |= 1u << (p[0] & 15);
         continue;
      }
      if (token & (1u << 28))
      {
         /* Predicated: by what follows the destination */
         CHECK(length >= 2 && length <= 8 && !(p[0] & (1u << 13)));
         by         = p[1];
         shorter[0] = p[0];
         memcpy(&shorter[1], &p[2], (length - 2) * 4);
         p          = shorter;
         length--;
      }
      count = parameters_of(major, p, length, q);
      memset(a, 0, sizeof(a));
      memset(b, 0, sizeof(b));
      memset(c, 0, sizeof(c));
      if (opcode == OP_IFC)
      {
         int runs;
         machine_read(m, vertex, major, &q[0], a);
         machine_read(m, vertex, major, &q[1], b);
         runs = machine_compares((token >> 16) & 7, a[0], b[0]);
         if (!runs)
            at = machine_skip(tokens, at, OP_IFC, OP_ENDIF, 1);
         continue;
      }
      if (opcode == OP_RET)
      {
         if (!calls)
            break;
         at = returns[--calls];
         continue;
      }
      if (opcode == OP_CALL || opcode == OP_CALLNZ)
      {
         size_t label = 1;
         if (opcode == OP_CALLNZ && !machine_asks(m, q[1].token))
            continue;
         while (     (tokens[label] & 0xFFFF) != OP_LABEL
               || (tokens[label + 1] & 0x7FF) != (q[0].token & 0x7FF))
         {
            CHECK((tokens[label] & 0xFFFF) != 0xFFFF);
            label += 1 + ((tokens[label] & 0xFFFF) == 0xFFFE
                  ? (tokens[label] >> 16) & 0x7FFF
                  : (tokens[label] >> 24) & 15);
         }
         CHECK(calls < 8);
         returns[calls++] = at;
         at               = label + 2;
         continue;
      }
      if (opcode == OP_IF)
      {
         if (!machine_asks(m, q[0].token))
            at = machine_skip(tokens, at, OP_IFC, OP_ENDIF, 1);
         continue;
      }
      if (opcode == OP_TEXKILL)
      {
         parameter_t of = q[0];
         of.token       = (of.token & 0xF000FFFFu) | ((uint32_t)XYZW << 16);
         machine_read(m, vertex, major, &of, a);
         for (i = 0; i < 4; i++)
            if (     (q[0].token & (0x10000u << i)) && a[i] < 0.0f
                  && (!by || machine_predicate(m, by, i)))
               m->killed = 1;
         continue;
      }
      if (opcode == OP_ELSE)
      {
         at = machine_skip(tokens, at, OP_IFC, OP_ENDIF, 0);
         continue;
      }
      if (opcode == OP_ENDIF)
         continue;
      if (opcode == OP_REP || opcode == OP_LOOP)
      {
         unsigned which = q[count - 1].token & 15;
         uint32_t times = m->ints[which];
         int step       = (int)((times >> 16) & 0xFF);
         int start      = (int)((times >> 8) & 0xFF);
         if (!(long_ints & (1u << which)))
            times &= 0xFF;
         if (!times)
            at = machine_skip(tokens, at, OP_REP, OP_ENDREP, 0);
         else
         {
            CHECK(loops < 4);
            loop_start[loops]  = at;
            loop_outer[loops]  = m->counter;
            loop_counts[loops] = opcode == OP_LOOP;
            loop_step[loops]   = step > 127 ? step - 256 : step;
            loop_left[loops++] = times;
            if (opcode == OP_LOOP)
               m->counter      = start;
         }
         continue;
      }
      if (opcode == OP_ENDREP || opcode == OP_ENDLOOP)
      {
         CHECK(loops);
         if (--loop_left[loops - 1])
         {
            at = loop_start[loops - 1];
            if (loop_counts[loops - 1])
               m->counter += loop_step[loops - 1];
         }
         else
            m->counter = loop_outer[--loops];
         continue;
      }
      if (opcode == OP_SETP)
      {
         machine_read(m, vertex, major, &q[1], a);
         machine_read(m, vertex, major, &q[2], b);
         for (i = 0; i < 4; i++)
            if (q[0].token & (0x10000u << i))
               m->predicate[i] = machine_compares((token >> 16) & 7, a[i],
                     b[i]);
         continue;
      }
      if (opcode == OP_BREAK || opcode == OP_BREAKC || opcode == OP_BREAKP)
      {
         int leaves = 1;
         if (opcode == OP_BREAKP)
            leaves = machine_predicate(m, q[0].token, 0);
         if (opcode == OP_BREAKC)
         {
            machine_read(m, vertex, major, &q[0], a);
            machine_read(m, vertex, major, &q[1], b);
            leaves = machine_compares((token >> 16) & 7, a[0], b[0]);
         }
         if (leaves)
         {
            CHECK(loops);
            at         = machine_skip(tokens, at, OP_REP, OP_ENDREP, 0);
            m->counter = loop_outer[--loops];
         }
         continue;
      }
      if (count >= 2)
         machine_read(m, vertex, major, &q[1], a);
      if (count >= 3 && opcode != OP_TEX && opcode != OP_TEXLDL
            && opcode != OP_TEXLDD)
         machine_read(m, vertex, major, &q[2], b);
      if (count >= 4)
         machine_read(m, vertex, major, &q[3], c);
      if (opcode == OP_MOVA)
      {
         for (i = 0; i < 4; i++)
            if (     (q[0].token & (0x10000u << i))
                  && (!by || machine_predicate(m, by, i)))
               m->address[i] = (int)floor(a[i] + 0.5);
         continue;
      }
      if (opcode == OP_TEX || opcode == OP_TEXLDL || opcode == OP_TEXLDD)
      {
         float across[4], down[4];
         if (opcode == OP_TEXLDD)
         {
            CHECK(count == 5);
            machine_read(m, vertex, major, &q[3], across);
            machine_read(m, vertex, major, &q[4], down);
         }
         machine_fetch(machine_sampler(tokens, q[2].token & 15),
               opcode == OP_TEXLDL ? 3 : opcode == OP_TEXLDD ? 4
               : (token >> 16) & 3, a, across, down, fetched);
      }
      p = &q[0].token;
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
            case OP_TEX: case OP_TEXLDL: case OP_TEXLDD:
               r[i] = fetched[i];
               break;
            case OP_DSX: case OP_DSY: r[i] = a[i]; break;
            case OP_CMP: r[i] = a[i] >= 0.0f ? b[i] : c[i]; break;
            case OP_DP2ADD: r[i] = a[0] * b[0] + a[1] * b[1] + c[0]; break;
            default: CHECK(0);
         }
      to = machine_register(m, vertex, major,
            ((p[0] >> 28) & 7) | ((p[0] >> 8) & 0x18), p[0] & 0x7FF, &mask);
      for (i = 0; i < 4; i++)
         if (     (p[0] & (0x10000u << i))
               && (!by || machine_predicate(m, by, i)))
         {
            float value = r[i];
            if (p[0] & (1u << 20))
               value = value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
            to[i] = nudge && opcode != OP_MOV ? nudged(value) : value;
            *mask |= 1u << i;
         }
   }
}

/* The console's texture fetches as arithmetic, which the interpreter
 * runs: the level in a register no program has and the gradients in two
 * more, and a fetch by them the sum machine_fetch makes. A fetch from
 * the wrong register then gives the wrong value. */
static void fetches_as_sums(uint32_t *code, size_t words)
{
   size_t i = 0;
   size_t first = words / 3;
   for (i = 0; i / 2 < first; i++)
   {
      uint32_t *pair = &code[(i / 2) * 3];
      uint32_t low   = (i & 1) ? (pair[1] >> 16) | (pair[2] << 16) : pair[0];
      unsigned what  = (i & 1) ? pair[2] >> 28 : (pair[1] >> 12) & 15;
      unsigned run   = (low >> 12) & 7;
      unsigned j;
      if (!((what >= 1 && what <= 6) || what == 13 || what == 14))
         continue;
      if (run && (low & 0xFFF) < first)
         first = low & 0xFFF;
      for (j = 0; j < run; j++)
      {
         uint32_t *w     = &code[((low & 0xFFF) + j) * 3];
         uint32_t from   = (w[0] >> 5) & 63;
         uint32_t to     = (w[0] >> 12) & 63;
         uint32_t if_set = w[1] >> 31 ? (uint32_t)3 << 27 : 0;
         unsigned op     = w[0] & 31;
         unsigned x = (w[0] >> 26) & 3, y = (w[0] >> 28) & 3, z = w[0] >> 30;
         int level       = ((w[1] >> 28) & 7) >= 2;
         int gradients   = w[2] & 1;
         int flat        = ((w[2] >> 14) & 3) == 1;
         uint32_t swizzle, bit = (uint32_t)1 << (16 + 2 * j);
         /* A fetch of a vertex, which it can do itself */
         if (!(low & bit) || !op)
            continue;
         CHECK(op == 1 || op == 18 || (op >= 24 && op <= 26));
         if (i & 1)
            pair[1] &= ~(bit << 16), pair[2] &= ~(bit >> 16);
         else
            pair[0] &= ~bit;
         if (op == 18)
         {
            /* Across and down of the first, then of the second */
            z = y;
            y = x;
         }
         /* Two have no third, whatever is said there */
         if (op == 1 && flat)
            z = x;
         swizzle = x | (((y - 1) & 3) << 2) | (((z - 2) & 3) << 4)
            | ((((op == 18 ? z : x) - 3) & 3) << 6);
         /* The greater of the operand and itself, all four */
         w[1] = (swizzle << 16) | (swizzle << 8) | if_set;
         w[2] = ((uint32_t)2 << 24) | (from << 16) | (from << 8)
            | 0xC0000000u;
         if (op >= 24)
            to = 63 - (op - 24);
         else if (op == 1 && level)
         {
            /* add: with the first component of r63 */
            w[1] = (swizzle << 16) | (0x6Cu << 8) | if_set;
            w[2] = (from << 16) | (63u << 8) | 0xC0000000u;
         }
         else if (op == 1 && gradients)
         {
            /* mad: r62 by r61 and the operand */
            uint32_t each = flat ? 0x60 : 0x40;
            w[1] = (each << 16) | (each << 8) | swizzle | if_set;
            w[2] = ((uint32_t)11 << 24) | (62u << 16) | (61u << 8) | from
               | 0xE0000000u;
         }
         w[0] = to | (0xFu << 16) | ((uint32_t)50 << 26);
      }
   }
}

/* The interpreter does nothing where a pixel is discarded: each of the
 * program's kills writes what it compared to a register of its own
 * instead, from r40 on. How many there are. */
static unsigned kills_as_writes(uint32_t *code, const unsigned char *kind,
      size_t instructions)
{
   unsigned kills = 0;
   size_t i;
   for (i = 0; i < instructions; i++)
   {
      uint32_t *w = &code[i * 3];
      if (kind[i] != 1 || ((w[2] >> 24) & 31) != 25)
         continue;
      CHECK(kills < 16 && !((w[0] >> 16) & 0xF));
      /* Set where greater, all four components */
      w[0] = (w[0] & ~(uint32_t)0x0000003F) | (40 + kills++)
         | ((uint32_t)0xF << 16);
      w[2] = (w[2] & ~((uint32_t)31 << 24)) | ((uint32_t)5 << 24);
   }
   return kills;
}

static unsigned compared, programs;
/* Set while a file is compared: a difference is counted, not fatal */
static int lenient;
static unsigned differences;

static machine_t reference, others[32];
static unsigned undecided;

/* Whether the Direct3D 9 program itself gives something else for
 * @wanted, one of the reference's outputs, with its results a last bit
 * off: a chain that takes numbers apart by their fractions does */
static int is_undecided(const float *wanted)
{
   size_t at = (size_t)(wanted - (const float*)&reference);
   unsigned i;
   for (i = 0; i < sizeof(others) / sizeof(others[0]); i++)
   {
      float other = ((const float*)&others[i])[at];
      if (!(fabs(other - *wanted) <= 2e-3f * (1.0f + (float)fabs(*wanted))))
         return 1;
   }
   return 0;
}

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
               if (is_undecided(&wanted[i]))
               {
                  undecided++;
                  continue;
               }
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
   float *value;
   if (output && major < 3)
   {
      if (usage == XENOS_SHADER_USAGE_POSITION)
         return machine_register(m, vertex, major, T_RASTOUT, 0, mask);
      if (usage == XENOS_SHADER_USAGE_FOG || usage == XENOS_SHADER_USAGE_PSIZE)
      {
         value  = machine_register(m, vertex, major, T_RASTOUT,
               usage == XENOS_SHADER_USAGE_FOG ? 1 : 2, mask);
         **mask &= 1;
         return value;
      }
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

/* A container as something that loads one reads it. */
typedef struct parsed_slot
{
   unsigned address, usage, index, flags, reg, mask, first;
} parsed_slot_t;

typedef struct parsed
{
   int vertex;
   uint32_t header[9];
   size_t table_bytes;
   size_t definitions_at, definitions_bytes;
   size_t description_at, description_bytes;
   size_t microcode_bytes;
   uint32_t *code;
   size_t code_words;
   unsigned element_count, interpolator_count, export_count, literal_count;
   unsigned outputs, highest;
   int position_reads;        /* fetches before the position's alloc */
   int other_definitions;     /* ints or bools: the tool writes none */
   parsed_slot_t elements[16], interpolators[16];
   unsigned short exports[512];
   unsigned literal_registers[64];
   float literals[64][4];
   uint32_t loops[32];
   uint32_t loops_defined;    /* a bit for each of them the container has */
   uint32_t loops_used;       /* and for each its control flow names */
   unsigned bools_used;       /* a bit for every 64 bools it names */
   uint32_t control, sampling;
} parsed_t;

static uint32_t big(const unsigned char *at)
{
   return ((uint32_t)at[0] << 24) | ((uint32_t)at[1] << 16)
      | ((uint32_t)at[2] << 8) | at[3];
}

/* What the control flow last looked at makes of each instruction: 1
 * arithmetic, 2 a fetch */
static unsigned char kinds[4096];
/* And whether it waits for the fetches before it */
static unsigned char waits[4096];

/* Whether it fetched a vertex before allocating its position */
static int position_fetched;
/* The int constants its loops count by */
static uint32_t loops_named;
/* The bool constants its control flow reads, a bit for every 64 */
static unsigned bools_named;

/* The highest register the microcode itself reads or writes */
static unsigned code_highest(const parsed_t *c)
{
   size_t count     = c->code_words / 3;
   size_t first     = count;
   size_t at        = 0;
   unsigned highest = 0;
   unsigned i, j;
   int fetched      = 0;
   int position_seen = 0;
   int params_seen  = 0;
   position_fetched = 0;
   loops_named      = 0;
   bools_named      = 0;
   memset(kinds, 0, sizeof(kinds));
   CHECK(count && count <= sizeof(kinds));
   while (at < first && at < count)
   {
      const uint32_t *pair = &c->code[at * 3];
      for (i = 0; i < 2; i++)
      {
         uint32_t low  = i ? (pair[1] >> 16) | (pair[2] << 16) : pair[0];
         unsigned high = i ? pair[2] >> 16 : pair[1] & 0xFFFF;
         unsigned what = high >> 12;
         if (what == 7)
            loops_named |= (uint32_t)1 << ((low >> 16) & 31);
         /* A jump or an exec on a bool */
         if (     what == 3 || what == 4
               || (what == 11 && !(low & 0x6000)))
            bools_named |= 1u << (3 - ((high >> 2) & 0xFF) / 64);
         if (what == 12 && ((high >> 9) & 3) == 2)
            params_seen = 1;
         /* The position's alloc: whether a vertex was fetched before */
         if (what == 12 && ((high >> 9) & 3) == 1 && !position_seen)
         {
            position_seen     = 1;
            position_fetched  = fetched;
         }
         if ((what >= 1 && what <= 6) || what == 13 || what == 14)
         {
            size_t address = low & 0xFFF;
            unsigned run   = (low >> 12) & 7;
            for (j = 0; j < run; j++)
            {
               CHECK(address + j < count);
               kinds[address + j] =
                  (unsigned char)(((low >> (16 + 2 * j)) & 1) ? 2 : 1);
               waits[address + j] =
                  (unsigned char)((low >> (17 + 2 * j)) & 1);
               if (     kinds[address + j] == 2
                     && !(c->code[(address + j) * 3] & 0x1F))
                  fetched = 1;
               /* Nothing is exported before its kind is allocated */
               if (     kinds[address + j] == 1
                     && (c->code[(address + j) * 3] & 0x8000))
               {
                  unsigned to = c->code[(address + j) * 3] & 63;
                  CHECK(to == 62 || to == 63 ? position_seen : to > 15 || params_seen);
               }
            }
            if (run && address < first)
               first = address;
         }
      }
      at++;
   }
   for (at = 0; at < count; at++)
   {
      const uint32_t *w = &c->code[at * 3];
      unsigned used[5];
      unsigned n = 0;
      if (kinds[at] == 2)
      {
         used[n++] = (w[0] >> 5) & 63;
         used[n++] = (w[0] >> 12) & 63;
      }
      else if (kinds[at] == 1)
      {
         if (!((w[0] >> 15) & 1))
         {
            if ((w[0] >> 16) & 15)
               used[n++] = w[0] & 63;
            if ((w[0] >> 20) & 15)
               used[n++] = (w[0] >> 8) & 63;
         }
         for (i = 0; i < 3; i++)
            if ((w[2] >> (31 - i)) & 1)
               used[n++] = (w[2] >> (16 - 8 * i)) & 63;
         /* A scalar operation with a constant: the third operand is
          * the constant, and its register is spelt in other bits */
         if ((w[0] >> 26) >= 42 && (w[0] >> 26) <= 47)
         {
            if ((w[2] >> 29) & 1)
               n--;
            used[n++] = (w[1] & 0x3C) | ((w[2] >> 28) & 2)
               | ((w[0] >> 26) & 1);
         }
      }
      for (i = 0; i < n; i++)
         if (used[i] > highest)
            highest = used[i];
   }
   return highest;
}

static void parse_container(const unsigned char *bytes, size_t size,
      parsed_t *c)
{
   const unsigned char *d, *list;
   unsigned i, count;
   uint32_t information;
   memset(c, 0, sizeof(*c));
   CHECK(size >= 36 + 4);
   for (i = 0; i < 9; i++)
      c->header[i] = big(bytes + 4 * i);
   CHECK((c->header[0] & ~(uint32_t)1) == 0x102A1100u);
   c->vertex = (int)(c->header[0] & 1);
   CHECK(c->header[1] <= size && c->header[1] + c->header[2] == size);
   CHECK(!c->header[3] && c->header[4] == 36 && !c->header[7]
         && !c->header[8]);
   c->table_bytes = big(bytes + 36);
   CHECK(40 + c->table_bytes <= c->header[6] && !(c->table_bytes & 3));
   /* The table says where its own strings and lists are */
   CHECK(big(bytes + 40) == 0x1C);
   if (c->header[5])
   {
      CHECK(c->header[5] == 40 + c->table_bytes);
      c->definitions_at    = c->header[5];
      c->definitions_bytes = c->header[6] - c->header[5];
      CHECK(big(bytes + c->header[5] + 16) + 20 == c->definitions_bytes);
   }
   else
      CHECK(c->header[6] == 40 + c->table_bytes);
   c->description_at    = c->header[6];
   c->description_bytes = c->header[1] - c->header[6];
   d                    = bytes + c->header[6];
   CHECK(c->description_bytes >= 32);
   c->microcode_bytes   = c->header[2];
   CHECK(big(d) + big(d + 4) == c->header[2] && !(big(d + 4) % 12));
   information           = big(d + 20);
   count                 = (information >> 5) & 31;
   CHECK((information & 31) == count && count <= 16);
   c->interpolator_count = count;
   if (c->vertex)
   {
      c->element_count = big(d + 28);
      c->export_count  = big(d + 32);
      CHECK(c->element_count <= 16 && c->export_count <= 512);
      CHECK(big(d + 24) == (c->element_count ? 1u : 0u));
      CHECK(!c->element_count || big(d + 36) == 0x290);
      list = d + 36 + 4 * big(d + 24);
      CHECK(c->description_bytes == (size_t)(list - d)
            + 4 * (c->element_count + count + c->export_count));
      for (i = 0; i < c->element_count; i++, list += 4)
      {
         uint32_t entry        = big(list);
         c->elements[i].address = entry & 0xFFF;
         c->elements[i].usage   = (entry >> 12) & 15;
         c->elements[i].index   = (entry >> 16) & 15;
         c->elements[i].flags   = entry >> 20;
      }
   }
   else
   {
      c->outputs = big(d + 28);
      CHECK(c->description_bytes == 32 + 4 * count);
      CHECK((big(d + 24) & 0xFFFF) == ((uint32_t)1 << count) - 1);
      list = d + 32;
   }
   for (i = 0; i < count; i++, list += 4)
   {
      uint32_t entry            = big(list);
      c->interpolators[i].index = entry & 15;
      c->interpolators[i].usage = (entry >> 4) & 15;
      c->interpolators[i].reg   = (entry >> 8) & 15;
      c->interpolators[i].mask  = (entry >> 12) & 15;
      c->interpolators[i].first = entry >> 16;
   }
   for (i = 0; i < c->export_count; i++, list += 4)
      c->exports[i] = (unsigned short)big(list);
   c->code_words = big(d + 4) / 4;
   c->code       = (uint32_t*)malloc(c->code_words * sizeof(uint32_t));
   CHECK(c->code);
   for (i = 0; i < c->code_words; i++)
      c->code[i] = big(bytes + c->header[1] + big(d) + 4 * i);
   if (c->definitions_at)
   {
      const unsigned char *e = bytes + c->definitions_at + 20;
      while (big(e))
      {
         unsigned first  = big(e) >> 16;
         unsigned floats = big(e) & 0xFFFF;
         unsigned k, j;
         CHECK(!(floats & 3) && big(e + 4) + floats * 4 <= big(d));
         for (k = 0; k < floats / 4; k++)
         {
            CHECK(c->literal_count < 64);
            CHECK(c->vertex ? first + k < 256
                  : first + k >= 256 && first + k < 512);
            c->literal_registers[c->literal_count] = (first + k) & 0xFF;
            for (j = 0; j < 4; j++)
            {
               uint32_t word = big(bytes + c->header[1] + big(e + 4)
                     + 16 * k + 4 * j);
               memcpy(&c->literals[c->literal_count][j], &word, 4);
            }
            c->literal_count++;
         }
         e += 8;
      }
      /* The int constants: each a loop's count, start and step */
      for (e += 4; big(e); e += 4 + 4 * (big(e) & 0xFFFF))
      {
         unsigned first = ((big(e) >> 16) - 8992) / 4;
         unsigned k;
         CHECK((big(e) >> 16) >= 8992 && !((big(e) >> 16) & 3));
         for (k = 0; k < (big(e) & 0xFFFF); k++)
         {
            CHECK(first + k < 32);
            CHECK(c->vertex ? first + k < 16 : first + k >= 16);
            c->loops[first + k]  = big(e + 4 + 4 * k);
            c->loops_defined    |= (uint32_t)1 << (first + k);
         }
      }
      /* Which of them, the last in the lowest bit */
      {
         uint32_t mask = 0;
         for (i = 0; i < 32; i++)
            if (c->loops_defined & ((uint32_t)1 << i))
               mask |= (uint32_t)1 << (31 - i);
         CHECK(big(bytes + c->definitions_at + 8) == mask);
      }
      if (big(e + 4))
         c->other_definitions = 1;
      /* Which fours of registers are defined: the highest four in
       * the lowest bit of the second word */
      {
         uint32_t blocks[2] = { 0, 0 };
         for (i = 0; i < c->literal_count; i++)
         {
            unsigned block = c->literal_registers[i] / 4;
            blocks[block >= 32] |= (uint32_t)1 << (31 - (block & 31));
         }
         CHECK(big(bytes + c->definitions_at) == blocks[0]);
         CHECK(big(bytes + c->definitions_at + 4) == blocks[1]);
      }
   }
   c->highest        = code_highest(c);
   c->loops_used     = loops_named;
   c->bools_used     = bools_named;
   c->control        = big(d + 8);
   c->sampling       = big(d + 12);
   /* A register the pixel's position is given in is one more that
    * is used, read or not */
   if (!c->vertex && ((c->control >> 18) & 1)
         && ((c->sampling >> 8) & 0xFF) > (uint32_t)c->highest)
      c->highest = (int)((c->sampling >> 8) & 0xFF);
   CHECK((big(d + 16) >> 16) == c->bools_used);
   /* The description's word for them: a bit for every two, the last
    * two in the lowest */
   {
      uint32_t pairs = 0;
      for (i = 0; i < 32; i++)
         if (c->loops_used & ((uint32_t)1 << i))
            pairs |= (uint32_t)1 << ((31 - i) / 2);
      CHECK((big(d + 16) & 0xFFFF) == pairs);
   }
   c->position_reads = position_fetched;
   if (!c->vertex)
      for (i = 0; i < count; i++)
         if (c->interpolators[i].reg > c->highest)
            c->highest = c->interpolators[i].reg;
}

/* A container some compiler built, described over again from what it
 * holds: the description, the definitions and the microcode have to
 * come out byte for byte. Not @strict, what the tool cannot know is
 * let pass: the field for bool and int constants used, and how an
 * older compiler flagged the last vertex element. */
static int container_rebuilt(const unsigned char *bytes, size_t size,
      int strict, const char *name)
{
   static parsed_t c, again;
   static unsigned short addresses[512];
   xenos_shader_t shader;
   unsigned char *made;
   size_t made_bytes;
   char error[128];
   unsigned i, j;
   int same = 1;
   parse_container(bytes, size, &c);
   memset(&shader, 0, sizeof(shader));
   shader.code             = c.code;
   shader.code_words       = c.code_words;
   shader.is_vertex        = (unsigned)c.vertex;
   shader.register_count   = c.highest + 1;
   shader.export_addresses = addresses;
   shader.literal_count    = c.literal_count;
   shader.loops_used       = c.loops_used;
   shader.bools_used       = c.bools_used;
   for (i = 0; i < 32; i++)
      if (c.loops_defined & ((uint32_t)1 << i))
      {
         shader.loops[shader.loop_count].constant_register =
            (unsigned char)i;
         shader.loops[shader.loop_count++].value = c.loops[i];
      }
   for (i = 0; i < c.literal_count; i++)
   {
      shader.literals[i].constant_register =
         (unsigned short)c.literal_registers[i];
      memcpy(shader.literals[i].value, c.literals[i], 16);
   }
   if (c.vertex)
   {
      shader.writes_position      = 1;
      shader.writes_point_size    = (c.control >> 25) & 1;
      shader.position_after_fetch = (unsigned)c.position_reads;
      shader.input_count          = c.element_count;
      shader.output_count    = c.interpolator_count;
      for (i = 0; i < c.element_count; i++)
      {
         shader.inputs[i].usage         = (unsigned char)c.elements[i].usage;
         shader.inputs[i].usage_index   = (unsigned char)c.elements[i].index;
         shader.inputs[i].fetch_address =
            (unsigned short)c.elements[i].address;
      }
      for (i = 0; i < c.export_count; i++)
         addresses[i] = (unsigned short)(c.exports[i] & 0xFFF);
   }
   else
   {
      shader.input_count  = c.interpolator_count;
      shader.color_mask   = c.outputs & 0xF;
      shader.writes_depth = (c.outputs >> 4) & 1;
      shader.kills        = (c.outputs >> 5) & 1;
      shader.reads_pixel_position    = (c.control >> 18) & 1;
      shader.pixel_position_register = (c.sampling >> 8) & 0xFF;
   }
   for (i = 0; i < c.interpolator_count; i++)
   {
      xenos_shader_slot_t *slot = c.vertex ? &shader.outputs[i]
         : &shader.inputs[i];
      slot->usage         = (unsigned char)c.interpolators[i].usage;
      slot->usage_index   = (unsigned char)c.interpolators[i].index;
      slot->slot_register = (unsigned char)c.interpolators[i].reg;
      slot->mask          = (unsigned char)c.interpolators[i].mask;
      if (c.vertex)
      {
         slot->export_first = (unsigned short)c.interpolators[i].first;
         for (j = slot->export_first; j < c.export_count; j++)
            if (c.exports[j] & 0x1000)
               break;
         CHECK(j < c.export_count);
         slot->export_count = (unsigned short)(j + 1 - slot->export_first);
      }
   }
   if (!xenos_shader_container(&shader, NULL, 0, &made, &made_bytes, error))
   {
      printf("        %s: %s\n", name, error);
      free(c.code);
      return 0;
   }
   parse_container(made, made_bytes, &again);
#define SAME(what) do { if (!(what)) { same = 0; \
   printf("        %s: differs in %s\n", name, #what); } } while (0)
   SAME(again.description_bytes == c.description_bytes);
   SAME(again.microcode_bytes == c.microcode_bytes
         && !memcmp(made + again.header[1], bytes + c.header[1],
            c.microcode_bytes));
   if (c.other_definitions && !strict)
      ;
   else
      SAME(again.definitions_bytes == c.definitions_bytes
            && !memcmp(made + again.definitions_at,
               bytes + c.definitions_at, c.definitions_bytes));
   for (i = 0; same && i < c.description_bytes; i += 4)
   {
      uint32_t mine   = big(made + again.description_at + i);
      uint32_t theirs = big(bytes + c.description_at + i);
      /* An older compiler's mark on the last vertex element */
      if (     !strict && c.vertex && c.element_count > 1
            && i == 40 + 4 * (c.element_count - 1)
            && ((theirs >> 20) & 3) == 2)
         theirs |= 0x100000;
      if (mine != theirs)
      {
         same = 0;
         printf("        %s: description word %u is %08lx, wanted %08lx\n",
               name, i / 4, (unsigned long)mine, (unsigned long)theirs);
      }
   }
#undef SAME
   free(made);
   free(c.code);
   free(again.code);
   return same;
}

/* @tokens translated and run on both sides, from the same inputs: the
 * translation put in its container, and the container taken apart the
 * way something that loads one does. */
static void run_both(const uint32_t *tokens, size_t count, const char *name)
{
   machine_t *const m = &reference;
   static parsed_t c;
   static float registers[64][4], constants[256][4], exports[64][4];
   static float vertex_floats[64];
   static unsigned export_masks[64];
   uint32_t bools[8];
   xenos_shader_t shader;
   unsigned char *container;
   size_t container_bytes;
   char error[128];
   unsigned i, j, *mask;
   const float *value;
   if (!xenos_shader_from_d3d9(tokens, count, &shader))
   {
      fprintf(stderr, "%s: %s\n", name, shader.error);
      exit(1);
   }
   CHECK(shader.code_words % 3 == 0 && shader.register_count <= 64);
   if (!xenos_shader_container(&shader, tokens, count, &container,
            &container_bytes, error))
   {
      fprintf(stderr, "%s: %s\n", name, error);
      exit(1);
   }
   parse_container(container, container_bytes, &c);
   CHECK(c.vertex == (int)shader.is_vertex);
   CHECK(c.code_words == shader.code_words);
   CHECK(c.highest + 1 == shader.register_count);
   CHECK(c.literal_count == shader.literal_count && !c.other_definitions);
   CHECK(c.loops_used == shader.loops_used);
   CHECK(!(c.loops_defined & ~shader.loops_used));
   CHECK(container_rebuilt(container, container_bytes, 1, name));
   memset(m, 0, sizeof(*m));
   memset(registers, 0, sizeof(registers));
   memset(exports, 0, sizeof(exports));
   memset(export_masks, 0, sizeof(export_masks));
   for (i = 0; i < 256; i++)
      for (j = 0; j < 4; j++)
         /* The last eight are of a size safe to divide by */
         constants[i][j] = m->constants[i][j] = i >= 248
            ? rng_float(0.5f, 2.0f) : rng_float(-2.0f, 2.0f);
   for (i = 0; i < c.literal_count; i++)
      memcpy(constants[c.literal_registers[i]], c.literals[i], 16);
   for (i = 0; i < 16; i++)
      for (j = 0; j < 4; j++)
      {
         m->inputs[i][j] = i >= 2 ? rng_float(0.5f, 2.0f)
            : rng_float(-2.0f, 2.0f);
         if (i < 8)
            m->textures[i][j] = rng_float(-2.0f, 2.0f);
      }
   /* The ints it does not define, which it is given: a few turns, a
    * start and a step either way. Where each stage's are */
   for (i = 0; i < 16; i++)
   {
      unsigned at = i + (c.vertex ? 0 : 16);
      m->ints[i]   = (rng() & 3) | ((rng() & 3) << 8)
         | (((rng() % 4 - 1) & 0xFF) << 16);
      if (!(c.loops_defined & ((uint32_t)1 << at)))
         c.loops[at] = m->ints[i];
   }
   /* The bools, where each stage's are; and the pixel's position in
    * the register the container says it arrives in */
   m->bools = rng() & 0xFFFF;
   memset(bools, 0, sizeof(bools));
   bools[c.vertex ? 0 : 4] = m->bools;
   for (j = 0; j < 4; j++)
      m->pixel[j] = rng_float(0.5f, 700.0f);
   CHECK(((c.control >> 18) & 1) == shader.reads_pixel_position);
   if (!c.vertex && ((c.control >> 18) & 1))
   {
      CHECK((c.sampling & 2) && ((c.sampling >> 8) & 0xFF) <= c.highest);
      memcpy(registers[(c.sampling >> 8) & 0xFF], m->pixel, 16);
      /* The facing is the sign of the first, of a zero too */
      m->face[0] = m->face[1] = m->face[2] = m->face[3] =
         rng() & 1 ? 1.0f : -1.0f;
      if (rng() % 4 == 0)
         m->pixel[0] = 0.0f;
      registers[(c.sampling >> 8) & 0xFF][0] =
         m->face[0] > 0.0f ? m->pixel[0] : -m->pixel[0];
   }
   /* Each input where the container says it is read from. A vertex
    * shader's fetches are filled in for a vertex of four floats an
    * element, the way Direct3D fills them in for a declaration. */
   if (c.vertex)
   {
      CHECK(c.element_count == shader.input_count);
      for (i = 0; i < c.element_count; i++)
      {
         uint32_t *fetch = &c.code[c.elements[i].address * 3];
         value = machine_slot(m, tokens, 0, c.elements[i].usage,
               c.elements[i].index, &mask);
         CHECK(value);
         CHECK(c.elements[i].address * 3u + 3 <= c.code_words);
         CHECK((fetch[0] & 0x07F80FFFu) == 0x05F80000u && !fetch[2]);
         CHECK(c.elements[i].flags == (unsigned)(c.element_count < 2 ? 0
                  : i == 0 ? 1 : i + 1 == c.element_count ? 3 : 0));
         fetch[1] |= (uint32_t)38 << 16;         /* 32_32_32_32_FLOAT */
         fetch[2]  = (c.element_count * 4) | ((uint32_t)(i * 4) << 8);
         memcpy(&vertex_floats[i * 4], value, 16);
      }
   }
   else
      for (i = 0; i < c.interpolator_count; i++)
      {
         value = machine_slot(m, tokens, 0, c.interpolators[i].usage,
               c.interpolators[i].index, &mask);
         CHECK(value);
         memcpy(registers[c.interpolators[i].reg], value, 16);
      }
   {
      unsigned kills = kills_as_writes(c.code, kinds, c.code_words / 3);
      CHECK(!kills == !shader.kills);
      CHECK(!kills || shader.register_count <= 40);
   }
   fetches_as_sums(c.code, c.code_words);
   CHECK(xenos_shader_bridge_run(c.code, c.code_words, c.vertex,
            &constants[0][0], &registers[0][0], vertex_floats,
            c.element_count * 4, &exports[0][0], export_masks, c.loops,
            bools));
   if (lenient)
      for (i = 0; i < sizeof(others) / sizeof(others[0]); i++)
      {
         others[i] = *m;
         nudge     = 0x9E3779B9u * (i + 1);
         machine_run(&others[i], tokens);
      }
   nudge = 0;
   machine_run(m, tokens);
   if (shader.kills && !lenient)
   {
      int killed = 0;
      for (i = 40; i < 56; i++)
         for (j = 0; j < 4; j++)
            killed |= registers[i][j] != 0.0f;
      CHECK(killed == m->killed);
   }
   if (c.vertex)
   {
      value = machine_slot(m, tokens, 1, XENOS_SHADER_USAGE_POSITION, 0,
            &mask);
      CHECK(shader.writes_position == (value && *mask));
      if (value)
         compare(name, 62, value, exports[62], *mask, export_masks[62]);
      value = machine_slot(m, tokens, 1, XENOS_SHADER_USAGE_PSIZE, 0, &mask);
      compare(name, 63, value ? value : m->point, exports[63],
            value ? *mask & 1 : 0, export_masks[63]);
      CHECK(((c.control >> 25) & 1) == (unsigned)(value && (*mask & 1)));
      for (i = 0; i < c.interpolator_count; i++)
      {
         const parsed_slot_t *slot = &c.interpolators[i];
         value = machine_slot(m, tokens, 1, slot->usage, slot->index,
               &mask);
         CHECK(value);
         compare(name, slot->reg, value, exports[slot->reg], *mask,
               export_masks[slot->reg]);
         /* Its exports are where the container says, all of them, the
          * last one marked */
         {
            unsigned listed = 0;
            unsigned found  = 0;
            size_t at;
            for (j = slot->first; ; j++)
            {
               const uint32_t *alu;
               CHECK(j < c.export_count);
               alu = &c.code[(c.exports[j] & 0xFFF) * 3];
               CHECK(((alu[0] >> 15) & 1) && (alu[0] & 63) == slot->reg);
               listed++;
               if (c.exports[j] & 0x1000)
                  break;
            }
            for (at = 0; at < c.code_words / 3; at++)
               if (     kinds[at] == 1
                     && (c.code[at * 3] & 0x803Fu) == (0x8000u | slot->reg))
                  found++;
            CHECK(found == listed);
         }
      }
   }
   else
   {
      compare(name, 61, m->depth, exports[61], m->depth_mask & 1,
            export_masks[61]);
      CHECK(((c.outputs >> 4) & 1) == (m->depth_mask & 1));
      for (i = 0; i < 4; i++)
      {
         compare(name, i, m->colors[i], exports[i], m->color_masks[i],
               export_masks[i]);
         CHECK(((c.outputs >> i) & 1) == (m->color_masks[i] != 0));
      }
   }
   free(c.code);
   free(container);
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
   (void)major;
   /* The pixel's position, which a pixel shader is given */
   if (!vertex && !safe && rng() % 8 == 0)
      return src(T_MISC, 0, swizzle, modifier);
   /* And which way its triangle faces */
   if (!vertex && major >= 3 && rng() % 12 == 0)
      return src(T_MISC, 1, swizzle, 0);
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

static void close_block(unsigned kind)
{
   op(kind == 3 ? OP_ENDREP : kind == 6 ? OP_ENDLOOP : OP_ENDIF, 0);
}

/* A bool, or its opposite: four the program is given, and b4 and b5
 * that it defines as set and as not */
static uint32_t any_bool(void)
{
   return src(T_CONSTBOOL, rng() % 6, XYZW, rng() & 1 ? 13 : 0);
}

/* p0, or not p0, by any of its components: by one, for a branch */
static uint32_t any_predicate(int replicate)
{
   return src(T_PREDICATE, 0, replicate ? (rng() & 3) * 0x55
         : rng() & 1 ? XYZW : rng() & 0xFF, rng() & 1 ? 13 : 0);
}

static void set_predicate(int vertex, unsigned major, unsigned mask)
{
   emit(OP_SETP | (3u << 24) | ((uint32_t)(1 + rng() % 6) << 16));
   emit(dst(T_PREDICATE, 0, mask, 0));
   emit(exact_source(vertex, major, 0, 0));
   emit(exact_source(vertex, major, 0, 0));
}

/* The one instruction from @start on predicated, if there is one with
 * something to write */
static void predicate_last(size_t start)
{
   size_t i;
   unsigned opcode;
   if (start >= program_length)
      return;
   opcode = program[start] & 0xFFFF;
   if (     ((program[start] >> 24) & 15) != program_length - start - 1
         || (opcode >= OP_CALL && opcode <= OP_LABEL)
         || (opcode >= OP_REP && opcode <= OP_BREAKC)
         || opcode == OP_SETP || opcode == OP_BREAKP)
      return;
   emit(0);
   for (i = program_length - 1; i > start + 2; i--)
      program[i] = program[i - 1];
   program[start + 2] = any_predicate(0);
   program[start]    += (1u << 28) | (1u << 24);
}

/* A random program of @length instructions, with branches and loops
 * around some of them when @flow, and in a vertex shader constants read
 * by the address register. What decides between two answers
 * (comparisons, fractions, a branch) or can leave the range of a float
 * (divisions, logarithms, powers) reads inputs and constants alone, so
 * that both sides start from the same bits. */
static void random_program(int vertex, unsigned major, unsigned length,
      int flow)
{
   static const unsigned char any[] = {
      OP_MOV, OP_ADD, OP_SUB, OP_MAD, OP_MUL, OP_DP3, OP_DP4, OP_MIN,
      OP_MAX, OP_LRP, OP_ABS, OP_DP2ADD, OP_SINCOS };
   static const unsigned char exact[] = {
      OP_SLT, OP_SGE, OP_FRC, OP_CMP, OP_RCP, OP_RSQ, OP_EXP, OP_LOG,
      OP_POW, OP_NRM };
   const unsigned temps = 6;
   unsigned i;
   /* 1 an if, 2 its else, 3 a rep, 4 an if on a bool, 5 its else,
    * 6 a loop */
   unsigned open[3];
   unsigned depth = 0;
   int predicates = rng() % 3 == 0;
   int called     = 0;
   unsigned kills = 0;
   unsigned singles = vertex && rng() % 3 == 0 ? 1 + rng() % 3 : 0;
   size_t start;
   program_length = 0;
   emit((vertex ? 0xFFFE0000u : 0xFFFF0000u) | (major << 8));
   if (vertex)
   {
      /* A table with the array that is addressed relatively, c98 on */
      static const uint32_t table[] = {
         0xFFFEu | (21u << 16), 0x42415443u,
         28, 68, 0xFFFE0300u, 1, 28, 0, 72,
         64, 2 | (98u << 16), 66, 48, 0,
         1 | (3u << 16), 1 | (4u << 16), 66, 0,
         0x00616161u, 0x00616161u, 0x335F7376u, 0x0000305Fu };
      for (i = 0; i < sizeof(table) / sizeof(table[0]); i++)
         emit(table[i]);
   }
   for (i = 0; i < 4; i++)
   {
      op(OP_DCL, 2);
      emit(0x80000000u | 5 | (i << 16));        /* texcoord i */
      emit(dst(T_INPUT, i, 0xF, 0));
   }
   if (!vertex)
   {
      op(OP_DCL, 2);
      emit(0x80000000u);
      emit(dst(T_MISC, 0, 0xF, 0));                /* vPos */
      if (major >= 3)
      {
         op(OP_DCL, 2);
         emit(0x80000000u);
         emit(dst(T_MISC, 1, 0xF, 0));             /* vFace */
      }
   }
   if (vertex && major >= 3)
      for (i = 0; i < 4; i++)
      {
         op(OP_DCL, 2);
         /* o0 the position, then texcoord 1 to 3 */
         emit(0x80000000u | (i ? 5 : 0) | (i << 16));
         emit(dst(T_OUTPUT, i, 0xF, 0));
      }
   /* Now and then a point's size (1) and a fog (2), one number each */
   for (i = 1; i < 3 && vertex && major >= 3; i++)
      if (singles & i)
      {
         op(OP_DCL, 2);
         emit(0x80000000u | (i == 1 ? XENOS_SHADER_USAGE_PSIZE
                  : XENOS_SHADER_USAGE_FOG));
         emit(dst(T_OUTPUT, 3 + i, 1, 0));
      }
   for (i = 0; i < 3; i++)
   {
      op(OP_DCL, 2);
      emit(0x80000000u | (uint32_t)(i == 0 ? 2 : i == 1 ? 3 : 4) << 27);
      emit(dst(T_SAMPLER, i, 0xF, 0));
   }
   /* Constants of its own: two of any value, c242 of the values
    * comparisons turn on, and c243 of addresses: 0, 1, 3 and -1 once
    * rounded */
   for (i = 0; i < 4; i++)
   {
      static const float addresses[4] = { 0.2f, 1.3f, 2.9f, -0.8f };
      float value[4];
      unsigned j;
      for (j = 0; j < 4; j++)
         value[j] = i < 2 ? rng_float(-1.0f, 1.0f)
            : i == 3 ? addresses[j]
            : j < 2 ? 0.0f : j == 2 ? 1.0f : -1.0f;
      op(OP_DEF, 5);
      /* Not all in a row: two runs of definitions */
      emit(dst(T_CONST, i ? 240 + i : 238, 0xF, 0));
      for (j = 0; j < 4; j++)
      {
         uint32_t bits;
         memcpy(&bits, &value[j], 4);
         emit(bits);
      }
   }
   /* Loops of two turns, three and none */
   for (i = 0; i < 3; i++)
   {
      op(OP_DEFI, 5);
      emit(dst(T_CONSTINT, i, 0xF, 0));
      emit(i == 2 ? 0 : 2 + i);
      emit(3 * i);
      emit(i ? 0xFFFFFFFFu : 2);
      emit(0);
   }
   for (i = 4; i < 6; i++)
   {
      op(OP_DEFB, 2);
      emit(dst(T_CONSTBOOL, i, 0xF, 0));
      emit(i == 4);
   }
   /* Every temporary starts from something */
   for (i = 0; i < temps; i++)
   {
      op(OP_MOV, 2);
      emit(dst(T_TEMP, i, 0xF, 0));
      emit(exact_source(vertex, major, 0, 0));
   }
   if (vertex)
   {
      op(OP_MOVA, 2);
      emit(dst(T_ADDRESS, 0, 0xF, 0));
      emit(src(T_CONST, 243, XYZW, 0));
   }
   if (predicates)
      set_predicate(vertex, major, 15);
   start = program_length;
   for (i = 0; i < length; i++)
   {
      unsigned mask     = 1 + rng() % 15;
      unsigned saturate = rng() % 5 == 0;
      uint32_t target   = dst(T_TEMP, rng() % temps, mask, saturate);
      unsigned turn     = rng() % 12;
      if (predicates && rng() % 3 == 0)
         predicate_last(start);
      start             = program_length;
      if (flow && turn == 0 && depth < 3)
      {
         unsigned kind = rng() % (predicates ? 4 : 3);
         if (kind == 3)
         {
            op(OP_IF, 1);
            emit(any_predicate(1));
            open[depth++] = 1;
         }
         else if (kind == 0)
         {
            emit(OP_IFC | (2u << 24) | ((uint32_t)(1 + rng() % 6) << 16));
            emit(exact_source(vertex, major, 0, 1));
            emit(exact_source(vertex, major, 0, 1));
            open[depth++] = 1;
         }
         else if (kind == 1)
         {
            op(OP_IF, 1);
            emit(any_bool());
            open[depth++] = 4;
         }
         else
         {
            /* Three it defines and three it is given */
            int counts = rng() & 1;
            op(counts ? OP_LOOP : OP_REP, counts ? 2 : 1);
            if (counts)
               emit(src(T_LOOPCOUNT, 0, XYZW, 0));
            emit(src(T_CONSTINT, rng() % 6, XYZW, 0));
            open[depth++] = counts ? 6 : 3;
         }
      }
      else if (flow && turn == 1 && depth)
      {
         if ((open[depth - 1] == 1 || open[depth - 1] == 4) && (rng() & 1))
         {
            op(OP_ELSE, 0);
            open[depth - 1]++;
         }
         else
            close_block(open[--depth]);
      }
      if (flow && turn == 5)
      {
         /* Out of the loop it is in, or on by its counter */
         unsigned within = depth;
         while (within && open[within - 1] != 3 && open[within - 1] != 6)
            within--;
         if (within && rng() % 3)
         {
            if (rng() % 4 == 0)
               op(OP_BREAK, 0);
            else if (predicates && (rng() & 1))
            {
               op(OP_BREAKP, 1);
               emit(any_predicate(1));
            }
            else
            {
               emit(OP_BREAKC | (2u << 24)
                     | ((uint32_t)(1 + rng() % 6) << 16));
               emit(exact_source(vertex, major, 0, 1));
               emit(exact_source(vertex, major, 0, 1));
            }
            continue;
         }
         if (within && vertex && open[within - 1] == 6)
         {
            op(OP_ADD, 4);
            emit(target);
            emit(src(T_CONST, 100 + rng() % 50, rng() & 0xFF, 0)
                  | (1u << 13));
            emit(src(T_LOOPCOUNT, 0, 0, 0));
            emit(any_source(temps));
            continue;
         }
      }
      if (!vertex && turn == 8 && rng() % 3 == 0)
      {
         /* A kill, of what both sides have the same bits of; not in a
          * loop, where the test would see its last turn alone */
         unsigned within = depth;
         while (within && open[within - 1] != 3 && open[within - 1] != 6)
            within--;
         if (!within && kills < 8)
         {
            op(OP_TEXKILL, 1);
            emit(dst(T_INPUT, rng() & 3, mask, 0));
            kills++;
            continue;
         }
      }
      if (flow && turn == 9)
      {
         /* One of the subroutines, or where something is so */
         unsigned label = rng() % 3;
         if (rng() & 1)
         {
            op(OP_CALL, 1);
            emit(src(T_LABEL, label, XYZW, 0));
         }
         else
         {
            op(OP_CALLNZ, 2);
            emit(src(T_LABEL, label, XYZW, 0));
            emit(predicates && (rng() & 1) ? any_predicate(1) : any_bool());
         }
         called = 1;
         continue;
      }
      if (predicates && turn == 7 && (rng() & 1))
      {
         set_predicate(vertex, major, mask);
         continue;
      }
      if (turn == 3 || turn == 4)
      {
         /* One operation in two instructions, a part of the register
          * each, as a PC's swizzles often force it: now and then with
          * something between them, or not quite the same operation,
          * or parts that overlap */
         static const unsigned char split[] = {
            OP_ADD, OP_SUB, OP_MUL, OP_MIN, OP_MAX, OP_MAD, OP_DP3 };
         unsigned opcode  = split[rng() % sizeof(split)];
         unsigned count   = opcode == OP_MAD ? 3 : 2;
         unsigned first   = 1 + rng() % 14;
         unsigned second  = ~first & 0xF & (1 + rng() % 15);
         unsigned which   = rng() % temps;
         unsigned odd     = rng() % 8;
         uint32_t sources[3];
         unsigned j;
         if (!second)
            second = ~first & 0xF;
         if (odd == 0)
            second |= first & (1 + rng() % 15);
         for (j = 0; j < count; j++)
            sources[j] = any_source(temps);
         op(opcode, 1 + count);
         emit(dst(T_TEMP, which, first, saturate));
         for (j = 0; j < count; j++)
            emit(sources[j]);
         if (rng() & 1)
         {
            op(OP_MOV, 2);
            emit(dst(T_TEMP, rng() % temps, 1 + rng() % 15, 0));
            emit(any_source(temps));
         }
         op(opcode, 1 + count);
         emit(dst(T_TEMP, which, second, odd == 1 ? !saturate : saturate));
         for (j = 0; j < count; j++)
         {
            uint32_t source = (sources[j] & ~(uint32_t)0x00FF0000)
               | ((uint32_t)(rng() & 0xFF) << 16);
            /* Negated where the other was not */
            if (odd == 2 && j == rng() % count)
            {
               static const unsigned char other[13] = {
                  1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 11 };
               source = (source & ~(uint32_t)0x0F000000)
                  | ((uint32_t)other[(source >> 24) & 0xF] << 24);
            }
            if (odd == 3 && j == 0)
               source = any_source(temps);
            emit(source);
         }
         continue;
      }
      if (turn == 6)
      {
         /* A texture, or a derivative. A cube's face is decided and a
          * cube and a projected one divide: those from what both sides
          * have the same bits of, and none of it zero */
         unsigned kind = rng() % 3;          /* 2D, cube, volume */
         unsigned how  = vertex ? 3 : rng() % (major >= 3 ? 6 : 3);
         int certain   = kind == 1 || how == 1;
         if (how == 5)
         {
            op(rng() & 1 ? OP_DSX : OP_DSY, 2);
            emit(target);
            emit(any_source(temps));
            continue;
         }
         if (how < 3)
            emit(OP_TEX | (3u << 24) | (how << 16));
         else
            op(how == 3 ? OP_TEXLDL : OP_TEXLDD, how == 3 ? 3 : 5);
         emit(target);
         emit(certain ? exact_source(vertex, major, 1, 0)
               : any_source(temps));
         emit(src(T_SAMPLER, kind, XYZW, 0));
         if (how == 4)
         {
            emit(any_source(temps));
            emit(any_source(temps));
         }
         continue;
      }
      if (vertex && turn == 2)
      {
         /* a0 anew, or constants read by it: one, or two at once */
         unsigned both = rng() & 1;
         unsigned j;
         if (rng() % 3 == 0)
         {
            op(OP_MOVA, 2);
            emit(dst(T_ADDRESS, 0, 1 + rng() % 15, 0));
            emit(src(T_CONST, 243, rng() & 0xFF, 0));
            continue;
         }
         op(both ? OP_ADD : OP_MOV, both ? 5 : 3);
         emit(target);
         for (j = 0; j <= both; j++)
         {
            static const unsigned char modifiers[] = { 0, 1, 11, 12 };
            emit(src(T_CONST, 100 + rng() % 50, rng() & 0xFF,
                     modifiers[rng() & 3]) | (1u << 13));
            emit(src(T_ADDRESS, 0, (rng() & 3) * 0x55, 0));
         }
         continue;
      }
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
   while (depth)
      close_block(open[--depth]);
   /* Out through every kind of output the stage has: a part and then
    * the rest of it now and then, the outputs' parts among each other */
   {
      static const unsigned types[2][4] = {
         { T_RASTOUT, T_OUTPUT, T_OUTPUT, T_ATTROUT },
         { T_OUTPUT, T_OUTPUT, T_OUTPUT, T_OUTPUT } };
      unsigned outputs = vertex ? 4 : 1;
      unsigned rest[4], turn;
      /* A depth, before the colour or after it */
      unsigned depth_turn = vertex ? 4 : rng() % 8;
      for (i = 0; i < outputs; i++)
         rest[i] = vertex && major >= 3 && i == 2 ? 3 : 15;
      for (turn = 0; turn < 3; turn++)
      {
         for (i = 1; i < 3 && turn < 2; i++)
            if ((singles & i) && (turn || (rng() & 1)))
            {
               op(rng() & 1 ? OP_MOV : OP_ADD, 0);
               if ((program[program_length - 1] & 0xFFFF) == OP_ADD)
               {
                  program[program_length - 1] |= 3u << 24;
                  emit(major < 3 ? dst(T_RASTOUT, i == 1 ? 2 : 1, 0xF, 0)
                        : dst(T_OUTPUT, 3 + i, 1, 0));
                  emit(any_source(temps));
               }
               else
               {
                  program[program_length - 1] |= 2u << 24;
                  emit(major < 3 ? dst(T_RASTOUT, i == 1 ? 2 : 1, 0xF, 0)
                        : dst(T_OUTPUT, 3 + i, 1, 0));
               }
               emit(src(T_TEMP, rng() % temps, (rng() & 3) * 0x55, 0));
            }
         if (turn == depth_turn)
         {
            op(rng() & 1 ? OP_MOV : OP_RCP, 2);
            emit(dst(T_DEPTHOUT, 0, 0xF, 0));
            emit(src(T_TEMP, rng() % temps, (rng() & 3) * 0x55, 0));
         }
         /* Over what they have, where p0 is set */
         for (i = 0; i < outputs && turn == 2 && predicates; i++)
         {
            unsigned type = vertex ? types[major >= 3][i] : T_COLOROUT;
            unsigned mask = (vertex && major >= 3 && i == 2 ? 3 : 15)
               & (1 + rng() % 15);
            if (!mask || (rng() & 1))
               continue;
            start = program_length;
            op(OP_MOV, 2);
            emit(dst(type, type == T_ATTROUT || type == T_RASTOUT ? 0 : i,
                     mask, type == T_ATTROUT || rng() % 8 == 0));
            emit(src(T_TEMP, rng() % temps, XYZW, 0));
            predicate_last(start);
         }
         for (i = 0; i < outputs && turn < 2; i++)
         {
            unsigned type = vertex ? types[major >= 3][i] : T_COLOROUT;
            unsigned mask = turn || (rng() & 1) ? rest[i]
               : rest[i] & (1 + rng() % 15);
            int saturate  = type == T_ATTROUT || rng() % 8 == 0;
            if (!mask)
               continue;
            rest[i] &= ~mask;
            if (rng() & 1)
            {
               op(OP_ADD, 3);
               emit(dst(type, type == T_ATTROUT || type == T_RASTOUT ? 0 : i,
                        mask, saturate));
               emit(any_source(temps));
               emit(any_source(temps));
               continue;
            }
            op(OP_MOV, 2);
            emit(dst(type, type == T_ATTROUT || type == T_RASTOUT ? 0 : i,
                     mask, saturate));
            emit(src(T_TEMP, rng() % temps, XYZW, 0));
         }
      }
   }
   if (called)
   {
      /* A few instructions each, the first calling the second in a
       * branch, and the third with a branch and a loop around it */
      unsigned label;
      op(OP_RET, 0);
      for (label = 0; label < 3; label++)
      {
         op(OP_LABEL, 1);
         emit(src(T_LABEL, label, XYZW, 0));
         if (label == 2)
         {
            op(OP_IF, 1);
            emit(any_bool());
         }
         for (i = 1 + rng() % 3; i; i--)
         {
            start = program_length;
            op(rng() & 1 ? OP_MAX : OP_ADD, 3);
            emit(dst(T_TEMP, rng() % temps, 1 + rng() % 15, 0));
            emit(any_source(temps));
            emit(any_source(temps));
            if (predicates && rng() % 3 == 0)
               predicate_last(start);
         }
         if (label == 0)
         {
            op(OP_CALLNZ, 2);
            emit(src(T_LABEL, 1, XYZW, 0));
            emit(any_bool());
         }
         if (label == 2)
         {
            op(OP_ELSE, 0);
            op(OP_REP, 1);
            emit(src(T_CONSTINT, 0, XYZW, 0));
            op(OP_ADD, 3);
            emit(dst(T_TEMP, rng() % temps, 1 + rng() % 15, 0));
            emit(any_source(temps));
            emit(any_source(temps));
            op(OP_ENDREP, 0);
            op(OP_ENDIF, 0);
         }
         op(OP_RET, 0);
      }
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
    * of control flow in front of the two instructions, and the empty
    * one after them */
   CHECK(shader.code_words == 15);
   CHECK(!shader.code[12] && !shader.code[13] && !shader.code[14]);
   CHECK((shader.code[0] & 0xFFF) == 2 && ((shader.code[0] >> 12) & 7) == 1);
   CHECK(((shader.code[0] >> 16) & 0xF) == 1);
   CHECK(((shader.code[1] >> 12) & 0xF) == 1);
   CHECK((shader.code[2] >> 28) == 12 && ((shader.code[2] >> 25) & 3) == 2);
   /* The multiply, in an exec after the one of the fetch it reads */
   CHECK((shader.code[3] & 0xFFF) == 3 && ((shader.code[3] >> 12) & 7) == 1);
   CHECK(((shader.code[3] >> 16) & 0xF) == 0);
   CHECK(((shader.code[4] >> 12) & 0xF) == 2);
   for (i = 6; i < 12; i += 3)
      if (i == 6)
      {
         uint32_t fetch = shader.code[i];
         CHECK((fetch & 0x1F) == 1);
         CHECK(((fetch >> 5) & 0x3F) == shader.inputs[0].slot_register);
         CHECK(((fetch >> 20) & 0x1F) == 3);
         CHECK(((fetch >> 26) & 3) == 1 && ((fetch >> 28) & 3) == 0);
         CHECK(shader.code[i + 1] == 0x1F1FF688u);
         CHECK(shader.code[i + 2] == 0x4000);
         fetches++;
      }
   CHECK(fetches == 1);
   xenos_shader_free(&shader);
   run_both(program, program_length, "texture");
}

/* A derivative: the texture unit's gradients of the register, x and z
 * across for dsx and y and w down for dsy, a pair of components a
 * fetch. Nothing here can say what the console answers. */
static void gradient_program(void)
{
   xenos_shader_t shader;
   unsigned i, j, fetches = 0;
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DSX, 2);
   emit(dst(T_TEMP, 0, 0x7, 0));
   emit(src(T_INPUT, 0, SWZ(2, 0, 1, 3), 0));
   op(OP_DSY, 2);
   emit(dst(T_TEMP, 0, 0x8, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   for (i = 0; i + 3 < shader.code_words; i += 3)
      if ((shader.code[i] & 0x1F) == 18 && (shader.code[i] & 0x80000))
      {
         static const unsigned char from[3][2] = {
            { 2, 0 }, { 1, 3 }, { 2, 3 } };
         static const unsigned char to[3] = { 0x3, 0x4, 0x8 };
         /* 0, 2 for dsx, 1, 3 for dsy: where each component is from */
         static const unsigned char taken[3] = { 0x88, 0x88, 0xDD };
         const uint32_t *copy = &shader.code[i + 3];
         CHECK(fetches < 3);
         CHECK(((shader.code[i] >> 5) & 63) == shader.inputs[0].slot_register);
         CHECK(((shader.code[i] >> 26) & 3) == from[fetches][0]);
         CHECK(((shader.code[i] >> 28) & 3) == from[fetches][1]);
         CHECK(((copy[0] >> 16) & 0xF) == to[fetches]);
         /* The third coordinate is the second again; no texture kind */
         CHECK((shader.code[i] >> 30) == from[fetches][1]);
         CHECK(shader.code[i + 1] == 0x1F1FF688u && !shader.code[i + 2]);
         /* Two bits a component, each the distance from its own place */
         for (j = 0; j < 4; j++)
            if (to[fetches] & (1u << j))
               CHECK(((((copy[1] >> 16) >> (2 * j)) + j) & 3)
                     == ((taken[fetches] >> (2 * j)) & 3));
         fetches++;
      }
   CHECK(fetches == 3);
   xenos_shader_free(&shader);
   run_both(program, program_length, "gradients");
}

/* An interpolator written a piece at a time: every instruction that
 * exports to it is listed for Direct3D, the last one marked. */
static void export_program(void)
{
   static parsed_t c;
   xenos_shader_t shader;
   unsigned char *container;
   size_t container_bytes;
   char error[128];
   unsigned i;
   program_length = 0;
   emit(0xFFFE0300);
   op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_OUTPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_OUTPUT, 1, 0xF, 0));
   op(OP_DCL, 2); emit(0x80000000u | 10); emit(dst(T_OUTPUT, 2, 0xF, 0));
   op(OP_MOV, 2);
   emit(dst(T_OUTPUT, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   for (i = 0; i < 3; i++)
   {
      op(OP_MOV, 2);
      emit(dst(T_OUTPUT, 1, i == 2 ? 0xC : 1u << i, 0));
      emit(src(T_CONST, i, XYZW, 0));
   }
   op(OP_MOV, 2);
   emit(dst(T_OUTPUT, 2, 0xF, 0));
   emit(src(T_CONST, 3, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(xenos_shader_container(&shader, program, program_length,
            &container, &container_bytes, error));
   parse_container(container, container_bytes, &c);
   /* Three instructions write the first: its x and y alone are what
    * a scalar half can write, and one of the two shares an instruction
    * with the vector half that writes z and w */
   CHECK(c.interpolator_count == 2 && c.export_count == 3);
   CHECK(c.interpolators[0].first == 0 && c.interpolators[1].first == 2);
   CHECK(c.interpolators[0].usage == 5 && c.interpolators[1].usage == 10);
   CHECK(!(c.exports[0] & 0xF000));
   CHECK((c.exports[1] & 0xF000) == 0x1000);
   CHECK((c.exports[2] & 0xF000) == 0x1000);
   for (i = 0; i < 3; i++)
      CHECK((c.exports[i] & 0xFFF) == c.elements[0].address + 2 + i);
   {
      const uint32_t *both = &c.code[(c.exports[1] & 0xFFF) * 3];
      CHECK(((both[0] >> 16) & 15) == 0xC);
      CHECK(((both[0] >> 20) & 15) == 1 || ((both[0] >> 20) & 15) == 2);
      CHECK((both[0] >> 26) == 5);
   }
   free(c.code);
   free(container);
   xenos_shader_free(&shader);
   run_both(program, program_length, "exports");
}

/* The same but for the registers: which those are shows in what comes
 * out (fetches_as_sums) */
static int same_fetch(const uint32_t *words, const uint32_t *wanted)
{
   return !((words[0] ^ wanted[0]) & 0xFFFC081Fu)
      && words[1] == wanted[1] && words[2] == wanted[2];
}

/* The program's texture fetches in order, and a bit of @waiting for
 * each that waits; and what it computes */
static void check_fetches(const char *name, const uint32_t (*wanted)[3],
      unsigned count, unsigned waiting)
{
   static parsed_t c;
   xenos_shader_t shader;
   unsigned char *container;
   size_t container_bytes;
   char error[128];
   unsigned i, at = 0;
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(xenos_shader_container(&shader, program, program_length,
            &container, &container_bytes, error));
   parse_container(container, container_bytes, &c);
   for (i = 0; i < c.code_words / 3; i++)
      if (kinds[i] == 2 && (c.code[i * 3] & 31))
      {
         CHECK(at < count);
         CHECK(same_fetch(&c.code[i * 3], wanted[at]));
         CHECK(waits[i] == ((waiting >> at) & 1));
         at++;
      }
   CHECK(at == count);
   free(c.code);
   free(container);
   xenos_shader_free(&shader);
   run_both(program, program_length, name);
}

/* Each kind of texture fetch, as the console compiler writes it: the
 * words here are its own for the same source but for the registers. A
 * level or a bias is set from the fourth coordinate by a fetch of its
 * own, which waits when it comes right after another fetch; a
 * projected one divides first; a cube is fetched by its face. */
static void fetch_kinds_program(void)
{
   static const uint32_t wanted[][3] = {
      { 0x9C080018u, 0x0F1FFFFFu, 0x00000000u },  /* setTexLOD r0.w */
      { 0x10081001u, 0x3F1FF688u, 0x00004000u },  /* biased */
      { 0x9C080018u, 0x0F1FFFFFu, 0x00000000u },  /* and again, waiting */
      { 0x10082001u, 0x2F1FF688u, 0x00004000u },  /* at that level */
      { 0x90183001u, 0x1F1FF688u, 0x00008000u }   /* a volume, by xyz */
   };
   static const uint32_t given[][3] = {
      { 0x10080039u, 0x0F1FFFFFu, 0x00000000u },
      { 0xB808001Au, 0x0F1FFFFFu, 0x00000000u },
      { 0x10082001u, 0x1F1FF688u, 0x00004001u },
      { 0x90080039u, 0x0F1FFFFFu, 0x00000000u },  /* a volume's have z */
      { 0x7808001Au, 0x0F1FFFFFu, 0x00000000u },
      { 0x90183001u, 0x1F1FF688u, 0x00008001u },
      { 0x10084061u, 0x1F1FF688u, 0x00004000u }
   };
   static const uint32_t in_vertex[][3] = {
      { 0x9C080038u, 0x0F1FFFFFu, 0x00000000u },
      { 0x11282021u, 0x2F1FF688u, 0x00004000u }
   };
   static parsed_t c;
   xenos_shader_t shader;
   unsigned char *container;
   size_t container_bytes;
   char error[128];
   unsigned i, at = 0, cubes = 0, fetched = 0;
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x90000000u); emit(dst(T_SAMPLER, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0xA0000000u); emit(dst(T_SAMPLER, 1, 0xF, 0));
   op(OP_DCL, 2); emit(0x98000000u); emit(dst(T_SAMPLER, 2, 0xF, 0));
   emit(OP_TEX | (3u << 24) | (2u << 16));        /* texldb */
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_SAMPLER, 0, XYZW, 0));
   op(OP_TEXLDL, 3);
   emit(dst(T_TEMP, 1, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_SAMPLER, 0, XYZW, 0));
   op(OP_TEX, 3);                                 /* a volume */
   emit(dst(T_TEMP, 2, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_SAMPLER, 1, XYZW, 0));
   emit(OP_TEX | (3u << 24) | (1u << 16));        /* texldp */
   emit(dst(T_TEMP, 3, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_SAMPLER, 0, XYZW, 0));
   op(OP_TEX, 3);                                 /* a cube */
   emit(dst(T_TEMP, 4, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_SAMPLER, 2, XYZW, 0));
   op(OP_ADD, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_TEMP, 1, XYZW, 0));
   op(OP_ADD, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_TEMP, 2, XYZW, 0));
   op(OP_ADD, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_TEMP, 3, XYZW, 0));
   op(OP_ADD, 3);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_TEMP, 4, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(shader.sampler_mask == 7);
   CHECK(xenos_shader_container(&shader, program, program_length,
            &container, &container_bytes, error));
   parse_container(container, container_bytes, &c);
   /* One float constant of the tool's own, the last, with the one and
    * a half a cube's place on its face is moved by */
   CHECK(c.literal_count == 1 && c.literal_registers[0] == 255);
   CHECK(c.literals[0][2] == 1.5f);
   for (i = 0; i < c.code_words / 3; i++)
   {
      const uint32_t *w = &c.code[i * 3];
      if (kinds[i] == 2)
      {
         /* In the order they were written, the first five as wanted;
          * and of them only the second level set waits */
         if (at < 5)
         {
            CHECK(same_fetch(w, wanted[at]));
            CHECK(waits[i] == (at == 2));
         }
         else if (at == 5)
         {
            /* The projected one, of the quotient: x, y and x */
            CHECK((w[0] >> 26) == 0x04 && w[1] == 0x1F1FF688u
                  && w[2] == 0x4000);
         }
         else
            /* The cube, by xyz of where its face and place are */
            CHECK((w[0] >> 26) == 0x24 && w[1] == 0x1F1FF688u
                  && w[2] == 0xC000 && ((w[0] >> 20) & 31) == 2);
         at++;
         fetched = i;
         continue;
      }
      if (kinds[i] != 1)
         continue;
      if (((w[2] >> 24) & 31) == 18)
      {
         /* cube = r.zzxy, r.yxzz: both of the input's register */
         CHECK((w[2] >> 30) == 3 && ((w[0] >> 16) & 15) == 15);
         CHECK(((w[2] >> 16) & 0xFF) == ((w[2] >> 8) & 0xFF));
         CHECK(((w[1] >> 16) & 0xFF) == 0xA6 && ((w[1] >> 8) & 0xFF) == 0xCD);
         /* Then the face kept beside one over twice the major axis,
          * taken without its sign; and s and t by that plus the tool's
          * constant: the console compiler's own words */
         CHECK(i + 2 < c.code_words / 3);
         CHECK((w[3] >> 26) == 19 && ((w[3] >> 16) & 0xFF) == 0x14);
         CHECK(w[4] == 0x001B1BC6u && (w[5] & 0x80));
         CHECK((w[5] >> 24) == 0xE2 && ((w[5] >> 16) & 0xFF) == (w[5] & 0x7F));
         CHECK(((w[8] >> 24) & 31) == 11 && ((w[6] >> 16) & 0xFF) == 3);
         CHECK((w[7] >> 8) == 0x006D6Cu && (w[8] >> 29) == 6);
         CHECK((w[8] & 0xFF) == 0xFF && (w[7] & 0xFF) == 0xC6);
         cubes++;
      }
   }
   CHECK(at == 7 && cubes == 1 && fetched);
   free(c.code);
   free(container);
   xenos_shader_free(&shader);
   run_both(program, program_length, "fetch kinds");
   /* With the gradients given, twice, and then where a fetch brought:
    * across, down and the fetch by them, the second across after the
    * first fetch; and a fetch from what the one before it brings waits */
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x80010005u); emit(dst(T_INPUT, 1, 0xF, 0));
   op(OP_DCL, 2); emit(0x90000000u); emit(dst(T_SAMPLER, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0xA0000000u); emit(dst(T_SAMPLER, 1, 0xF, 0));
   for (i = 0; i < 2; i++)
   {
      op(OP_TEXLDD, 5);
      emit(dst(T_TEMP, i, 0xF, 0));
      emit(src(T_INPUT, 0, XYZW, 0));
      emit(src(T_SAMPLER, i, XYZW, 0));
      emit(src(T_INPUT, 1, XYZW, 0));
      emit(src(T_INPUT, 0, SWZ(2, 3, 1, 0), 0));
   }
   op(OP_TEX, 3);
   emit(dst(T_TEMP, 2, 0xF, 0));
   emit(src(T_TEMP, 1, XYZW, 0));
   emit(src(T_SAMPLER, 0, XYZW, 0));
   op(OP_ADD, 3);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_TEMP, 2, XYZW, 0));
   emit(0x0000FFFF);
   check_fetches("given gradients", given, 7, 0x48);
   /* A cube by gradients that are constants: what they are copied to is
    * not where the place on the cube is */
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x98000000u); emit(dst(T_SAMPLER, 0, 0xF, 0));
   op(OP_TEXLDD, 5);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_SAMPLER, 0, XYZW, 0));
   emit(src(T_CONST, 0, XYZW, 0));
   emit(src(T_CONST, 1, XYZW, 11));
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   {
      const uint32_t *w = shader.code;
      unsigned words    = shader.code_words;
      for (at = 0; at + 9 <= words; at += 3)
         if (w[at + 1] == 0x0F1FFFFFu && (w[at] & 31) == 25)
            break;
      CHECK(at + 9 <= words && (w[at + 3] & 31) == 26 && (w[at + 6] & 31) == 1);
      CHECK(((w[at] >> 5) & 63) != ((w[at + 3] >> 5) & 63));
      CHECK(((w[at] >> 5) & 63) != ((w[at + 6] >> 5) & 63));
      CHECK(((w[at + 3] >> 5) & 63) != ((w[at + 6] >> 5) & 63));
      CHECK(w[at + 8] == 0xC001);
      /* The last to write it is what works the place out */
      for (i = at - 3; (w[i] & 63) != ((w[at + 6] >> 5) & 63)
            || !((w[i] >> 16) & 15); i -= 3)
         CHECK(i > 6);
      CHECK(((w[i + 2] >> 24) & 31) == 11);
   }
   xenos_shader_free(&shader);
   /* In a vertex shader texldl alone, of the samplers after a pixel
    * shader's 16, once the vertex is there */
   program_length = 0;
   emit(0xFFFE0300);
   op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_OUTPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x90000000u); emit(dst(T_SAMPLER, 2, 0xF, 0));
   op(OP_TEXLDL, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_SAMPLER, 2, XYZW, 0));
   op(OP_ADD, 3);
   emit(dst(T_OUTPUT, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(0x0000FFFF);
   check_fetches("vertex texture", in_vertex, 2, 1);
   i               = program_length - 9;
   CHECK((program[i] & 0xFFFF) == OP_TEXLDL);
   program[i]      = OP_TEX | (3u << 24);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "vertex shader"));
}

/* A derivative of a register into that register: it is made in two
 * halves, and the first is not to write what the second reads. */
static void overlapping_gradient_program(void)
{
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_MUL, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_CONST, 0, XYZW, 0));
   op(OP_DSY, 2);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_TEMP, 0, SWZ(2, 3, 0, 1), 0));
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(0x0000FFFF);
   run_both(program, program_length, "derivative of itself");
}

static unsigned made_of(unsigned *registers)
{
   xenos_shader_t shader;
   unsigned i, count = 0;
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   *registers = shader.register_count;
   /* What the execs run */
   for (i = 0; ; i++)
   {
      const uint32_t *pair = &shader.code[(i / 2) * 3];
      uint32_t low  = (i & 1) ? (pair[1] >> 16) | (pair[2] << 16) : pair[0];
      unsigned what = (i & 1) ? pair[2] >> 28 : (pair[1] >> 12) & 15;
      CHECK((i / 2) * 3 + 2 < shader.code_words);
      if (what == 1 || what == 2)
         count += (low >> 12) & 7;
      if (what == 2)
         break;
   }
   xenos_shader_free(&shader);
   run_both(program, program_length, "made short");
   return count;
}

/* What a program's instructions and registers come to: copies are not
 * made, what nothing reads is not worked out, a result goes out without
 * a register between, and a register is used again. */
static void short_programs(void)
{
   unsigned registers, i;
   /* Copies of an input and a constant, one read turned round and
    * negated; and something nothing reads */
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, SWZ(3, 2, 1, 0), 1));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 1, 0xF, 0));
   emit(src(T_CONST, 3, XYZW, 0));
   op(OP_MUL, 3);
   emit(dst(T_TEMP, 2, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   op(OP_MAD, 4);
   emit(dst(T_TEMP, 3, 0xF, 0));
   emit(src(T_TEMP, 0, SWZ(1, 0, 3, 2), 1));
   emit(src(T_TEMP, 1, SWZ(2, 2, 0, 1), 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 3, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(made_of(&registers) == 1 && registers == 1);
   /* The copy is of what was there before it changed */
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_ADD, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_CONST, 0, XYZW, 0));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 1, 0xF, 0));
   emit(src(T_TEMP, 0, SWZ(1, 2, 3, 0), 0));
   op(OP_ADD, 3);
   emit(dst(T_TEMP, 0, 0x2, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_CONST, 1, XYZW, 0));
   op(OP_ADD, 3);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_TEMP, 1, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(made_of(&registers) == 3 && registers <= 3);
   /* Eight registers one after another, never two at once */
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   for (i = 0; i < 8; i++)
   {
      op(OP_MUL, 3);
      emit(dst(T_TEMP, i, 0xF, 0));
      emit(i ? src(T_TEMP, i - 1, XYZW, 0) : src(T_INPUT, 0, XYZW, 0));
      emit(src(T_INPUT, 0, XYZW, 0));
   }
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 7, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(made_of(&registers) == 8 && registers == 2);
   /* A copy made in a branch, read after it in the one around it and
    * after both: only where the branch ran is it that. And what goes
    * out is clamped where the copy out of the program was */
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x80010005u); emit(dst(T_INPUT, 1, 0xF, 0));
   op(OP_MUL, 3);
   emit(dst(T_TEMP, 1, 0xF, 0));
   emit(src(T_INPUT, 1, XYZW, 0));
   emit(src(T_CONST, 0, XYZW, 0));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 2, 0xF, 0));
   emit(src(T_TEMP, 1, XYZW, 0));
   emit(OP_IFC | (2u << 24) | (1u << 16));
   emit(src(T_INPUT, 0, 0, 0));
   emit(src(T_CONST, 1, 0, 0));
   emit(OP_IFC | (2u << 24) | (1u << 16));
   emit(src(T_INPUT, 0, 0x55, 0));
   emit(src(T_CONST, 1, 0x55, 0));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 1, 0xF, 0));
   emit(src(T_CONST, 2, XYZW, 0));
   op(OP_ENDIF, 0);
   op(OP_ADD, 3);
   emit(dst(T_TEMP, 2, 0xF, 0));
   emit(src(T_TEMP, 1, XYZW, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   op(OP_ENDIF, 0);
   emit(OP_IFC | (2u << 24) | (1u << 16));
   emit(src(T_INPUT, 1, 0, 0));
   emit(src(T_CONST, 1, 0xAA, 0));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 1, 0xF, 0));
   emit(src(T_CONST, 4, XYZW, 0));
   op(OP_ENDIF, 0);
   op(OP_ADD, 3);
   emit(dst(T_TEMP, 2, 0xF, 0));
   emit(src(T_TEMP, 2, XYZW, 0));
   emit(src(T_TEMP, 1, XYZW, 0));
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 1));
   emit(src(T_TEMP, 2, XYZW, 0));
   emit(0x0000FFFF);
   for (i = 0; i < 24; i++)
      run_both(program, program_length, "copies in branches");
   CHECK(made_of(&registers) >= 6);
}

/* A branch on a bool right after a vertex shader's fetches, and a
 * pixel kill: the jump waits for the fetches by an instruction of its
 * own that does nothing, lands past the else or on it, and the kill is
 * a comparison of a register with its own negative that writes
 * nothing. */
static void branch_and_kill_programs(void)
{
   static parsed_t c;
   xenos_shader_t shader;
   unsigned char *container;
   size_t container_bytes;
   char error[128];
   unsigned i, kills = 0;
   program_length = 0;
   emit(0xFFFE0300);
   op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_OUTPUT, 0, 0xF, 0));
   op(OP_IF, 1);
   emit(src(T_CONSTBOOL, 3, XYZW, 0));
   op(OP_MOV, 2);
   emit(dst(T_OUTPUT, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   op(OP_ELSE, 0);
   op(OP_MOV, 2);
   emit(dst(T_OUTPUT, 0, 0xF, 0));
   emit(src(T_CONST, 7, XYZW, 0));
   op(OP_ENDIF, 0);
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(shader.bools_used == 8);
   /* The fetch and the wait; the position's alloc, which is not left
    * to one side of the branch; the jump on bool 3 to the else; one
    * side; the jump over the other; the other; the end */
   CHECK((shader.code[0] & 0xFFFFF000u) == 0x10092000u);
   CHECK((shader.code[1] >> 16) == 0 && (shader.code[2] >> 28) == 12);
   CHECK((shader.code[4] & 0xFFFF) == (0xB000 | (3 << 2)));
   CHECK((shader.code[3] & 0x7FFF) == 5);
   CHECK((shader.code[7] & 0xFFFF) == 0xB000);
   CHECK((shader.code[6] & 0x7FFF) == (0x2000 | 6));
   CHECK((shader.code[8] >> 28) == 1);
   CHECK(((shader.code[10] >> 12) & 0xF) == 2 && !(shader.code[9] & 0x7000));
   xenos_shader_free(&shader);
   for (i = 0; i < 8; i++)
      run_both(program, program_length, "bool branch");

   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   op(OP_TEXKILL, 1);
   emit(dst(T_TEMP, 0, 0x6, 0));
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(shader.kills);
   CHECK(xenos_shader_container(&shader, program, program_length,
            &container, &container_bytes, error));
   parse_container(container, container_bytes, &c);
   CHECK(c.outputs == 0x21);
   for (i = 0; i < c.code_words / 3; i++)
   {
      const uint32_t *w = &c.code[i * 3];
      if (kinds[i] != 1 || ((w[2] >> 24) & 31) != 25)
         continue;
      /* Nothing written; -r.yyzy against r.yyzy */
      CHECK(!((w[0] >> 16) & 0xFF) && (w[2] >> 30) == 3);
      CHECK(((w[2] >> 16) & 0xFF) == ((w[2] >> 8) & 0xFF));
      CHECK(((w[1] >> 26) & 1) && !((w[1] >> 25) & 1));
      CHECK(((w[1] >> 16) & 0xFF) == ((w[1] >> 8) & 0xFF));
      CHECK(((w[1] >> 8) & 0xFF) == (1 | (2 << 6)));
      kills++;
   }
   CHECK(kills == 1);
   free(c.code);
   free(container);
   xenos_shader_free(&shader);
   run_both(program, program_length, "kill");
}

/* A sine and cosine into the register they are taken of: whichever
 * of the two would overwrite the angle is made last. */
static void sincos_program(void)
{
   unsigned angle, again;
   for (angle = 0; angle < 4; angle++)
   {
      program_length = 0;
      emit(0xFFFF0300);
      op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
      op(OP_MOV, 2);
      emit(dst(T_TEMP, 0, 0xF, 0));
      emit(src(T_INPUT, 0, XYZW, 0));
      op(OP_SINCOS, 2);
      emit(dst(T_TEMP, 0, 0x3, 0));
      emit(src(T_TEMP, 0, angle * 0x55, 0));
      op(OP_MOV, 2);
      emit(dst(T_COLOROUT, 0, 0xF, 0));
      emit(src(T_TEMP, 0, XYZW, 0));
      emit(0x0000FFFF);
      /* Of several angles: near zero the wrong order shows nothing */
      for (again = 0; again < 8; again++)
         run_both(program, program_length, "sincos");
   }
}

/* A loop that is the last thing in a program and writes the colour:
 * the colour's alloc comes before the loop, not on every turn of it,
 * and an exec that runs nothing ends the program after it. */
static void loop_program(void)
{
   xenos_shader_t shader;
   unsigned i, first = 0xFFFF;
   unsigned alloc_at = 0xFFFF, start_at = 0xFFFF, end_at = 0xFFFF;
   unsigned last = 0;
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DEFI, 5);
   emit(dst(T_CONSTINT, 0, 0xF, 0));
   emit(3); emit(0); emit(0); emit(0);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   op(OP_REP, 1);
   emit(src(T_CONSTINT, 0, XYZW, 0));
   op(OP_ADD, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   op(OP_ENDREP, 0);
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(shader.loop_count == 1 && shader.loops[0].constant_register == 31);
   CHECK(shader.loops[0].value == 3 && shader.loops_used == 0x80000000u);
   for (i = 0; i / 2 < first && i / 2 < shader.code_words / 3; i++)
   {
      const uint32_t *pair = &shader.code[(i / 2) * 3];
      uint32_t low  = (i & 1) ? (pair[1] >> 16) | (pair[2] << 16) : pair[0];
      unsigned high = (i & 1) ? pair[2] >> 16 : pair[1] & 0xFFFF;
      unsigned what = high >> 12;
      if (what == 1 || what == 2)
      {
         if ((low & 0xFFF) < first)
            first = low & 0xFFF;
         last = what;
         /* The one that ends it runs nothing */
         CHECK(what == 1 || !((low >> 12) & 7));
      }
      else if (what == 12)
      {
         CHECK(alloc_at == 0xFFFF);
         alloc_at = i;
      }
      else if (what == 7)
      {
         start_at = i;
         CHECK(((low >> 16) & 31) == 31);
      }
      else if (what == 8)
      {
         end_at = i;
         /* Back to the loop's first, and its start past this */
         CHECK((low & 0x1FFF) == start_at + 1);
         CHECK((shader.code[(start_at / 2) * 3 + (start_at & 1)]
                  >> (start_at & 1 ? 16 : 0) & 0x1FFF) == i + 1);
      }
   }
   CHECK(alloc_at < start_at && start_at < end_at && end_at != 0xFFFF);
   CHECK(last == 2);
   xenos_shader_free(&shader);
   run_both(program, program_length, "loop");
}

static void define(unsigned index, float x, float y, float z, float w)
{
   float values[4];
   unsigned i;
   values[0] = x; values[1] = y; values[2] = z; values[3] = w;
   op(OP_DEF, 5);
   emit(dst(T_CONST, index, 0xF, 0));
   for (i = 0; i < 4; i++)
   {
      uint32_t bits;
      memcpy(&bits, &values[i], 4);
      emit(bits);
   }
}

static void add_to(unsigned temp, unsigned type, unsigned index,
      unsigned swizzle)
{
   op(OP_ADD, 3);
   emit(dst(T_TEMP, temp, 0xF, 0));
   emit(src(T_TEMP, temp, XYZW, 0));
   emit(src(type, index, swizzle, 0));
}

static void compared_with(unsigned opcode, unsigned how, unsigned component)
{
   emit(opcode | (2u << 24) | ((uint32_t)how << 16));
   emit(src(T_TEMP, 1, 0, 0));
   emit(src(T_CONST, 0, component * 0x55, 0));
}

/* Loops that add up what they did, so that a turn too many, one too
 * few or part of one shows. */
static void counted_loop_programs(void)
{
   xenos_shader_t shader;
   unsigned i, stage, ends = 0;
   /* Constants by aL: from a start by a step down, of a loop inside
    * one whose turns it is given as i15, which is where the first
    * defined one would go */
   program_length = 0;
   emit(0xFFFE0300);
   op(OP_DEFI, 5);
   emit(dst(T_CONSTINT, 0, 0xF, 0));
   emit(3); emit(5); emit(0xFFFFFFFEu); emit(0);
   op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_INPUT, 0, 0xF, 0));
   op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_OUTPUT, 0, 0xF, 0));
   op(OP_MOV, 2);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   op(OP_REP, 1);
   emit(src(T_CONSTINT, 0, XYZW, 0));
   add_to(0, T_INPUT, 0, XYZW);
   op(OP_ENDREP, 0);
   op(OP_LOOP, 2);
   emit(src(T_LOOPCOUNT, 0, XYZW, 0));
   emit(src(T_CONSTINT, 15, XYZW, 0));
   for (i = 0; i < 3; i++)
   {
      if (i == 1)
      {
         op(OP_LOOP, 2);
         emit(src(T_LOOPCOUNT, 0, XYZW, 0));
         emit(src(T_CONSTINT, 0, XYZW, 0));
      }
      op(OP_ADD, 4);
      emit(dst(T_TEMP, 0, 0xF, 0));
      emit(src(T_TEMP, 0, XYZW, 0));
      emit(src(T_CONST, 60 + 20 * i, XYZW, 0) | (1u << 13));
      emit(src(T_LOOPCOUNT, 0, 0, 0));
      if (i == 1)
         op(OP_ENDLOOP, 0);
   }
   op(OP_ENDLOOP, 0);
   op(OP_MOV, 2);
   emit(dst(T_OUTPUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(shader.loop_count == 1 && shader.loops[0].constant_register == 14);
   CHECK(shader.loops[0].value == 0x00FE0503u);
   CHECK(shader.loops_used == 0xC000u);
   xenos_shader_free(&shader);
   for (i = 0; i < 16; i++)
      run_both(program, program_length, "loop by aL");

   /* Broken out of from inside an if in an if, with one that would
    * break in an if that never runs; the loop itself in an if, a loop
    * around that one with a break of its own, and more after each */
   for (stage = 0; stage < 2; stage++)
   {
      int vertex = stage;
      program_length = 0;
      emit(vertex ? 0xFFFE0300 : 0xFFFF0300);
      op(OP_DEFI, 5);
      emit(dst(T_CONSTINT, 0, 0xF, 0));
      emit(9); emit(0); emit(0); emit(0);
      op(OP_DEFI, 5);
      emit(dst(T_CONSTINT, 1, 0xF, 0));
      emit(3); emit(0); emit(0); emit(0);
      define(0, 0.0f, 100.0f, 2.0f, 4.0f);
      define(1, 1.0f, 0.0f, 9.0f, 16.0f);
      op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
      if (vertex)
      {
         op(OP_DCL, 2);
         emit(0x80000000u);
         emit(dst(T_OUTPUT, 0, 0xF, 0));
      }
      for (i = 0; i < 4; i++)
      {
         op(OP_MOV, 2);
         emit(dst(T_TEMP, i, 0xF, 0));
         emit(src(T_CONST, 0, 0, 0));
      }
      compared_with(OP_IFC, 4, 1);              /* if r1.x < 100 */
      op(OP_REP, 1);
      emit(src(T_CONSTINT, 1, XYZW, 0));
      op(OP_REP, 1);
      emit(src(T_CONSTINT, 0, XYZW, 0));
      add_to(1, T_CONST, 1, 0);
      compared_with(OP_IFC, 1, 1);              /* r1.x > 100: never */
      op(OP_BREAK, 0);
      compared_with(OP_BREAKC, 1, 0);
      op(OP_ENDIF, 0);
      compared_with(OP_IFC, 1, 2);              /* r1.x > 2 */
      compared_with(OP_IFC, 4, 1);              /* r1.x < 100 */
      add_to(2, T_INPUT, 0, XYZW);
      compared_with(OP_BREAKC, 3, 3);           /* r1.x >= 4 */
      add_to(2, T_CONST, 1, XYZW);
      op(OP_ENDIF, 0);
      add_to(3, T_INPUT, 0, XYZW);
      op(OP_ENDIF, 0);
      add_to(0, T_INPUT, 0, XYZW);
      op(OP_ENDREP, 0);
      add_to(3, T_CONST, 1, XYZW);
      compared_with(OP_IFC, 3, 2);
      op(OP_IF, 1);
      emit(src(T_CONSTBOOL, 1, XYZW, 0));
      op(OP_BREAK, 0);
      op(OP_ENDIF, 0);
      op(OP_ELSE, 0);
      add_to(3, T_CONST, 1, SWZ(3, 2, 1, 0));
      op(OP_ENDIF, 0);
      add_to(0, T_CONST, 1, XYZW);
      op(OP_ENDREP, 0);
      add_to(0, T_CONST, 1, SWZ(3, 3, 3, 3));
      op(OP_ELSE, 0);
      op(OP_REP, 1);                            /* never gets here */
      emit(src(T_CONSTINT, 1, XYZW, 0));
      compared_with(OP_BREAKC, 3, 0);
      op(OP_ENDREP, 0);
      add_to(0, T_CONST, 0, SWZ(1, 1, 1, 1));
      op(OP_ENDIF, 0);
      add_to(2, T_CONST, 1, SWZ(1, 0, 3, 2));
      add_to(0, T_TEMP, 2, SWZ(1, 2, 3, 0));
      add_to(0, T_TEMP, 3, SWZ(2, 3, 0, 1));
      add_to(0, T_TEMP, 1, XYZW);
      op(OP_MOV, 2);
      emit(dst(vertex ? T_OUTPUT : T_COLOROUT, 0, 0xF, 0));
      emit(src(T_TEMP, 0, XYZW, 0));
      emit(0x0000FFFF);
      for (i = 0; i < 4; i++)
         run_both(program, program_length, "broken out of");
      CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
      /* The console's loops end where their level says so */
      for (i = 0; i < 48 && i / 2 < shader.code_words / 3; i++)
      {
         const uint32_t *pair = &shader.code[(i / 2) * 3];
         uint32_t low  = (i & 1) ? (pair[1] >> 16) | (pair[2] << 16)
            : pair[0];
         unsigned high = (i & 1) ? pair[2] >> 16 : pair[1] & 0xFFFF;
         if ((high >> 12) == 2)
            break;
         if ((high >> 12) == 8)
         {
            CHECK(high == 0x8000 && (low & 0x200000));
            ends++;
         }
      }
      xenos_shader_free(&shader);
   }
   CHECK(ends == 6);
   /* And one of more turns than the console's counts, written out */
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DEFI, 5);
   emit(dst(T_CONSTINT, 0, 0xF, 0));
   emit(300); emit(0); emit(0); emit(0);
   define(0, 0.0f, 1.0f, 2.0f, 280.0f);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0xF, 0));
   for (i = 0; i < 2; i++)
   {
      op(OP_MOV, 2);
      emit(dst(T_TEMP, i, 0xF, 0));
      emit(src(T_CONST, 0, 0, 0));
   }
   op(OP_REP, 1);
   emit(src(T_CONSTINT, 0, XYZW, 0));
   add_to(1, T_CONST, 0, SWZ(1, 1, 1, 1));
   compared_with(OP_BREAKC, 3, 3);
   add_to(0, T_CONST, 0, SWZ(1, 2, 1, 2));
   op(OP_ENDREP, 0);
   add_to(0, T_INPUT, 0, XYZW);
   add_to(0, T_TEMP, 1, XYZW);
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(0x0000FFFF);
   run_both(program, program_length, "broken out of, written out");
}

/* Where a cube fetch's number goes beside an array of constants that is
 * addressed relatively: below what the program's table says is its, and
 * nowhere if there is no table. */
static void made_constant_program(void)
{
   xenos_shader_t shader;
   unsigned tabled;
   for (tabled = 0; tabled < 2; tabled++)
   {
      program_length = 0;
      emit(0xFFFE0300);
      if (tabled)
      {
         emit(0xFFFE | (13u << 16));
         emit(0x42415443u);
         emit(28); emit(0); emit(0xFFFE0300u); emit(1); emit(28);
         emit(0); emit(0);
         emit(0); emit(2 | (200u << 16)); emit(56); emit(0); emit(0);
      }
      op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_INPUT, 0, 0xF, 0));
      op(OP_DCL, 2); emit(0x80000000u); emit(dst(T_OUTPUT, 0, 0xF, 0));
      op(OP_DCL, 2); emit(0x98000000u); emit(dst(T_SAMPLER, 0, 0xF, 0));
      op(OP_MOVA, 2);
      emit(dst(T_ADDRESS, 0, 1, 0));
      emit(src(T_INPUT, 0, XYZW, 0));
      op(OP_TEXLDL, 3);
      emit(dst(T_TEMP, 0, 0xF, 0));
      emit(src(T_INPUT, 0, XYZW, 0));
      emit(src(T_SAMPLER, 0, XYZW, 0));
      op(OP_ADD, 4);
      emit(dst(T_OUTPUT, 0, 0xF, 0));
      emit(src(T_TEMP, 0, XYZW, 0));
      emit(src(T_CONST, 200, XYZW, 0) | (1u << 13));
      emit(src(T_ADDRESS, 0, 0, 0));
      emit(0x0000FFFF);
      if (tabled)
      {
         CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
         CHECK(shader.literal_count == 1
               && shader.literals[0].constant_register == 199);
         xenos_shader_free(&shader);
      }
      else
      {
         CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
         CHECK(!shader.code && strstr(shader.error, "no table"));
      }
   }
}

/* What is not translated is refused, and says what it was. */
static void refused_program(void)
{
   xenos_shader_t shader;
   program_length = 0;
   emit(0xFFFF0300);
   op(OP_DEFI, 5);
   emit(dst(T_CONSTINT, 0, 0xF, 0));
   emit(256); emit(0); emit(1); emit(0);
   op(OP_LOOP, 2);                              /* past what one counts */
   emit(src(T_LOOPCOUNT, 0, XYZW, 0));
   emit(src(T_CONSTINT, 0, XYZW, 0));
   op(OP_ENDLOOP, 0);
   emit(0x0000FFFF);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "255 turns"));
   program_length = 1;
   op(OP_BREAK, 0);
   emit(0x0000FFFF);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "outside a loop"));
   program_length = 1;
   op(OP_CALL, 1);                              /* of nothing */
   emit(src(T_LABEL, 3, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "there is none of"));
   program_length--;
   op(OP_RET, 0);
   op(OP_LABEL, 1);                             /* of itself */
   emit(src(T_LABEL, 3, XYZW, 0));
   op(OP_CALL, 1);
   emit(src(T_LABEL, 3, XYZW, 0));
   op(OP_RET, 0);
   emit(0x0000FFFF);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "nested too deep"));
   program_length = 1;
   op(OP_IF, 1);                                /* p0 that no setp sets */
   emit(src(T_PREDICATE, 0, 0, 0));
   op(OP_ENDIF, 0);
   emit(0x0000FFFF);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "not p0"));
   /* aL inside a rep in its loop: the console's is the rep's */
   program_length = 0;
   emit(0xFFFE0300);
   op(OP_LOOP, 2);
   emit(src(T_LOOPCOUNT, 0, XYZW, 0));
   emit(src(T_CONSTINT, 0, XYZW, 0));
   op(OP_REP, 1);
   emit(src(T_CONSTINT, 1, XYZW, 0));
   op(OP_MOV, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_CONST, 0, XYZW, 0) | (1u << 13));
   emit(src(T_LOOPCOUNT, 0, 0, 0));
   op(OP_ENDREP, 0);
   op(OP_ENDLOOP, 0);
   emit(0x0000FFFF);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "inside a rep"));
   program_length = 0;
   emit(0xFFFF0300);
   emit(OP_IFC | (2u << 24) | (1u << 16));      /* never closed */
   emit(src(T_CONST, 0, 0, 0));
   emit(src(T_CONST, 1, 0, 0));
   emit(0x0000FFFF);
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && strstr(shader.error, "left open"));
   program[0] = 0xFFFF0101;
   CHECK(!xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(!shader.code && shader.error[0]);
}

/* The two shaders RetroArch's libxenon video driver carries
 * (gfx/drivers/xenon360_gfx.c), built by the console's compiler: what
 * the container writer has to reproduce, and whose constant table the
 * one out of a Direct3D 9 token stream has to match. */
static const uint32_t console_pixel[] =
{
   0x102a1100, 0x000000b4, 0x0000003c, 0x00000000, 0x00000024, 0x00000000,
   0x0000008c, 0x00000000, 0x00000000, 0x00000064, 0x0000001c, 0x00000057,
   0xffff0300, 0x00000001, 0x0000001c, 0x00000000, 0x00000050, 0x00000030,
   0x00030000, 0x00010000, 0x00000040, 0x00000000, 0x54657874, 0x75726553,
   0x616d706c, 0x657200ab, 0x0004000c, 0x00010001, 0x00010000, 0x00000000,
   0x70735f33, 0x5f300032, 0x2e302e32, 0x30333533, 0x2e3000ab, 0x00000000,
   0x0000003c, 0x10000100, 0x00000008, 0x00000000, 0x00001842, 0x00010003,
   0x00000001, 0x00003050, 0x0000f1a0, 0x00011002, 0x00001200, 0xc4000000,
   0x00001003, 0x00002200, 0x00000000, 0x10081001, 0x1f1ff688, 0x00004000,
   0xc80f8000, 0x00000000, 0xe2010100, 0x00000000, 0x00000000, 0x00000000
};
static const uint32_t console_vertex[] =
{
   0x102a1101, 0x0000009c, 0x00000078, 0x00000000, 0x00000024, 0x00000000,
   0x00000058, 0x00000000, 0x00000000, 0x00000030, 0x0000001c, 0x00000023,
   0xfffe0300, 0x00000000, 0x00000000, 0x00000000, 0x0000001c, 0x76735f33,
   0x5f300032, 0x2e302e32, 0x30333533, 0x2e3000ab, 0x00000000, 0x00000078,
   0x00110002, 0x00000000, 0x00000000, 0x00001842, 0x00000001, 0x00000003,
   0x00000002, 0x00000290, 0x00100003, 0x0000a004, 0x00305005, 0x00003050,
   0x0001f1a0, 0x00001007, 0x00001008, 0x70153003, 0x00001200, 0xc2000000,
   0x00001006, 0x00001200, 0xc4000000, 0x00002007, 0x00002200, 0x00000000,
   0x05f82000, 0x00000688, 0x00000000, 0x05f81000, 0x00000688, 0x00000000,
   0x05f80000, 0x00000fc8, 0x00000000, 0xc80f803e, 0x00000000, 0xe2020200,
   0xc8038000, 0x00b0b000, 0xe2000000, 0xc80f8001, 0x00000000, 0xe2010100,
   0x00000000, 0x00000000, 0x00000000
};
/* Two of RetroArch's own programs as the console SDK's fxc
 * (2.0.21256.0) builds them: the stock vertex shader, and a pixel
 * shader that defines constants. */
static const uint32_t sdk_vertex[] =
{
   0x102a1101, 0x000000d0, 0x00000090, 0x00000000, 0x00000024, 0x00000000,
   0x0000008c, 0x00000000, 0x00000000, 0x00000064, 0x0000001c, 0x00000057,
   0xfffe0300, 0x00000001, 0x0000001c, 0x00000000, 0x00000050, 0x00000030,
   0x00020000, 0x00040000, 0x00000040, 0x00000000, 0x246d6f64, 0x656c5669,
   0x65775072, 0x6f6a00ab, 0x00030003, 0x00040004, 0x00010000, 0x00000000,
   0x76735f33, 0x5f300032, 0x2e302e32, 0x31323536, 0x2e3000ab, 0x00000000,
   0x00000090, 0x00110003, 0x00000000, 0x00000000, 0x00001842, 0x00000001,
   0x00000003, 0x00000002, 0x00000290, 0x00100003, 0x0000a004, 0x00305005,
   0x00003050, 0x0001f1a0, 0x00001009, 0x0000100a, 0x70153003, 0x00001200,
   0xc2000000, 0x00003006, 0x00001200, 0xc4000000, 0x00002009, 0x00002200,
   0x00000000, 0x05f83000, 0x00000e88, 0x00000000, 0x05f81000, 0x00000688,
   0x00000000, 0x05f80000, 0x00000fc8, 0x00000000, 0xc80f0002, 0x00c60000,
   0x8b030203, 0xc80f0002, 0x00b13434, 0xab030102, 0xc80f803e, 0x006c0034,
   0xab030002, 0xc8038000, 0x00b0b000, 0xe2000000, 0xc80f8001, 0x00000000,
   0xe2010100, 0x00000000, 0x00000000, 0x00000000
};
static const uint32_t sdk_pixel[] =
{
   0x102a1100, 0x000000cc, 0x00000064, 0x00000000, 0x00000024, 0x00000084,
   0x000000ac, 0x00000000, 0x00000000, 0x0000005c, 0x0000001c, 0x0000004f,
   0xffff0300, 0x00000001, 0x0000001c, 0x00000000, 0x00000048, 0x00000030,
   0x00020000, 0x00010000, 0x00000038, 0x00000000, 0x616c7068, 0x6100abab,
   0x00000003, 0x00010001, 0x00010000, 0x00000000, 0x70735f33, 0x5f300032,
   0x2e302e32, 0x31323536, 0x2e3000ab, 0x00000000, 0x00000001, 0x00000000,
   0x00000000, 0x00000014, 0x01fc0010, 0x00000000, 0x00000000, 0x00000000,
   0x00000000, 0x00000040, 0x00000024, 0x10000000, 0x00000000, 0x00000000,
   0x00000000, 0x00000000, 0x00000001, 0x00000000, 0x00000000, 0x00000000,
   0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
   0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x3f800000, 0x3d4ccccd,
   0x00000000, 0x00000000, 0x1001c400, 0x22000000, 0xc80f8000, 0x00716cc6,
   0x0cff00ff, 0x00000000, 0x00000000, 0x00000000
};
/* The pixel shader's constant table the way a PC's bytecode has it */
static const uint32_t console_pixel_table[25] =
{
   0x0000001C, 0x00000057, 0xFFFF0300, 0x00000001, 0x0000001C, 0x00000000,
   0x00000050, 0x00000030, 0x00000003, 0x00000001, 0x00000040, 0x00000000,
   0x74786554, 0x53657275, 0x6C706D61, 0xAB007265, 0x000C0004, 0x00010001,
   0x00000001, 0x00000000, 0x335F7370, 0x3200305F, 0x322E302E, 0x33353330,
   0xAB00302E
};

/* A vertex shader that says how large its point is */
static const uint32_t sdk_sprite[] =
{
   0x102a1101, 0x00000084, 0x00000054, 0x00000000, 0x00000024, 0x00000000,
   0x00000058, 0x00000000, 0x00000000, 0x00000030, 0x0000001c, 0x00000023,
   0xfffe0300, 0x00000000, 0x00000000, 0x00000000, 0x0000001c, 0x76735f33,
   0x5f300032, 0x2e302e32, 0x31323536, 0x2e3000ab, 0x00000000, 0x00000054,
   0x02010000, 0x00000000, 0x00000000, 0x00000000, 0x00000001, 0x00000001,
   0x00000000, 0x00000290, 0x00000003, 0x10011003, 0x00001200, 0xc2000000,
   0x00002004, 0x00001200, 0xc4000000, 0x00000003, 0x00002200, 0x00000000,
   0x05f80000, 0x00000688, 0x00000000, 0x1410803f, 0x0000006c, 0xe2000000,
   0xc80f803e, 0x00000000, 0xe2000000, 0x00000000, 0x00000000, 0x00000000,
};

static void console_programs(void)
{
   static unsigned char bytes[sizeof(console_vertex)];
   static unsigned char big_bytes[2048];
   xenos_shader_t shader;
   unsigned char *container;
   size_t container_bytes;
   char error[128];
   unsigned i;
   for (i = 0; i < sizeof(console_pixel) / 4; i++)
   {
      bytes[4 * i]     = (unsigned char)(console_pixel[i] >> 24);
      bytes[4 * i + 1] = (unsigned char)(console_pixel[i] >> 16);
      bytes[4 * i + 2] = (unsigned char)(console_pixel[i] >> 8);
      bytes[4 * i + 3] = (unsigned char)console_pixel[i];
   }
   CHECK(container_rebuilt(bytes, sizeof(console_pixel), 1, "console pixel"));
   /* The same program from a PC's bytecode: its table comes out as
    * the console compiler wrote it */
   program_length = 0;
   emit(0xFFFF0300);
   emit(0xFFFE | (26u << 16));
   emit(0x42415443);
   for (i = 0; i < 25; i++)
      emit(console_pixel_table[i]);
   op(OP_DCL, 2); emit(0x80000000u | 5); emit(dst(T_INPUT, 0, 0x3, 0));
   op(OP_DCL, 2); emit(0x80000000u | 10); emit(dst(T_INPUT, 1, 0xF, 0));
   op(OP_DCL, 2); emit(0x90000000u); emit(dst(T_SAMPLER, 0, 0xF, 0));
   op(OP_TEX, 3);
   emit(dst(T_TEMP, 0, 0xF, 0));
   emit(src(T_INPUT, 0, XYZW, 0));
   emit(src(T_SAMPLER, 0, XYZW, 0));
   op(OP_MOV, 2);
   emit(dst(T_COLOROUT, 0, 0xF, 0));
   emit(src(T_TEMP, 0, XYZW, 0));
   emit(0x0000FFFF);
   CHECK(xenos_shader_from_d3d9(program, program_length, &shader));
   CHECK(xenos_shader_container(&shader, program, program_length,
            &container, &container_bytes, error));
   CHECK(container_bytes >= 36 + 104 + 40);
   CHECK(!memcmp(container + 36, bytes + 36, 104));
   /* And its description, word for word */
   CHECK(big(container + 24) == 0x8C);
   CHECK(!memcmp(container + 0x8C, bytes + 0x8C, 40));
   free(container);
   xenos_shader_free(&shader);
   for (i = 0; i < sizeof(console_vertex) / 4; i++)
   {
      bytes[4 * i]     = (unsigned char)(console_vertex[i] >> 24);
      bytes[4 * i + 1] = (unsigned char)(console_vertex[i] >> 16);
      bytes[4 * i + 2] = (unsigned char)(console_vertex[i] >> 8);
      bytes[4 * i + 3] = (unsigned char)console_vertex[i];
   }
   CHECK(container_rebuilt(bytes, sizeof(console_vertex), 1,
            "console vertex"));
   for (i = 0; i < sizeof(sdk_vertex) / 4; i++)
   {
      big_bytes[4 * i]     = (unsigned char)(sdk_vertex[i] >> 24);
      big_bytes[4 * i + 1] = (unsigned char)(sdk_vertex[i] >> 16);
      big_bytes[4 * i + 2] = (unsigned char)(sdk_vertex[i] >> 8);
      big_bytes[4 * i + 3] = (unsigned char)sdk_vertex[i];
   }
   CHECK(container_rebuilt(big_bytes, sizeof(sdk_vertex), 1, "SDK vertex"));
   for (i = 0; i < sizeof(sdk_pixel) / 4; i++)
   {
      big_bytes[4 * i]     = (unsigned char)(sdk_pixel[i] >> 24);
      big_bytes[4 * i + 1] = (unsigned char)(sdk_pixel[i] >> 16);
      big_bytes[4 * i + 2] = (unsigned char)(sdk_pixel[i] >> 8);
      big_bytes[4 * i + 3] = (unsigned char)sdk_pixel[i];
   }
   CHECK(container_rebuilt(big_bytes, sizeof(sdk_pixel), 1, "SDK pixel"));
   for (i = 0; i < sizeof(sdk_sprite) / 4; i++)
   {
      big_bytes[4 * i]     = (unsigned char)(sdk_sprite[i] >> 24);
      big_bytes[4 * i + 1] = (unsigned char)(sdk_sprite[i] >> 16);
      big_bytes[4 * i + 2] = (unsigned char)(sdk_sprite[i] >> 8);
      big_bytes[4 * i + 3] = (unsigned char)sdk_sprite[i];
   }
   CHECK(container_rebuilt(big_bytes, sizeof(sdk_sprite), 1, "SDK sprite"));
}

/* A float constant's register and count by its name, in a constant
 * table that starts at @table: a PC's (@swap 0) or a console's. */
static uint32_t table_word(const unsigned char *at, unsigned bytes, int swap)
{
   uint32_t value = 0;
   unsigned i;
   for (i = 0; i < bytes; i++)
      value |= (uint32_t)at[i] << (8 * (swap ? bytes - 1 - i : i));
   return value;
}

/* A shader the console's compiler built from the source @tokens was
 * built from on a PC: run by the interpreter with the same named
 * constants and the same inputs as the Direct3D 9 program, it should
 * give what that gives. Says how many components did. */
static void pair_program(const uint32_t *tokens, size_t count,
      const unsigned char *bytes, size_t size, unsigned *same,
      unsigned *other)
{
   static machine_t m;
   static parsed_t c;
   static float registers[64][4], constants[256][4], exports[64][4];
   static float vertex_floats[64];
   static unsigned export_masks[64];
   static unsigned char pc[65536];
   const unsigned char *theirs;
   size_t at, pc_bytes = 0;
   unsigned i, j, k, *mask;
   const float *value;
   parse_container(bytes, size, &c);
   CHECK(c.vertex == ((tokens[0] >> 16) == 0xFFFE));
   memset(&m, 0, sizeof(m));
   memset(registers, 0, sizeof(registers));
   memset(constants, 0, sizeof(constants));
   memset(exports, 0, sizeof(exports));
   memset(export_masks, 0, sizeof(export_masks));
   for (i = 0; i < 256; i++)
      for (j = 0; j < 4; j++)
         m.constants[i][j] = rng_float(0.25f, 2.0f);
   /* The PC's table out of its comment */
   for (at = 1; at < count && (tokens[at] & 0xFFFF) != 0xFFFF; )
   {
      if ((tokens[at] & 0xFFFF) != 0xFFFE)
      {
         at += 1 + ((tokens[at] >> 24) & 0xF);
         continue;
      }
      if (tokens[at + 1] == 0x42415443u && !pc_bytes)
      {
         pc_bytes = (((tokens[at] >> 16) & 0x7FFF) - 1) * 4;
         CHECK(pc_bytes <= sizeof(pc));
         for (i = 0; i < pc_bytes; i++)
            pc[i] = (unsigned char)(tokens[at + 2 + i / 4] >> (8 * (i & 3)));
      }
      at += 1 + ((tokens[at] >> 16) & 0x7FFF);
   }
   /* Every float constant the console's table names, from the
    * register the PC's table has that name in */
   theirs = bytes + 40;
   for (i = 0; i < table_word(theirs + 12, 4, 1); i++)
   {
      const unsigned char *entry = theirs + table_word(theirs + 16, 4, 1)
         + 20 * i;
      const char *name = (const char*)theirs + table_word(entry, 4, 1);
      if (table_word(entry + 4, 2, 1) != 2)
         continue;
      for (j = 0; pc_bytes && j < table_word(pc + 12, 4, 0); j++)
      {
         const unsigned char *mine = pc + table_word(pc + 16, 4, 0) + 20 * j;
         if (strcmp(name, (const char*)pc + table_word(mine, 4, 0)))
            continue;
         for (k = 0; k < table_word(entry + 8, 2, 1)
               && k < table_word(mine + 8, 2, 0); k++)
            memcpy(constants[(table_word(entry + 6, 2, 1) + k) & 0xFF],
                  m.constants[(table_word(mine + 6, 2, 0) + k) & 0xFF], 16);
      }
   }
   for (i = 0; i < c.literal_count; i++)
      memcpy(constants[c.literal_registers[i]], c.literals[i], 16);
   /* Three turns by one from nothing, where a count is given */
   for (i = 0; i < 16; i++)
   {
      unsigned at = i + (c.vertex ? 0 : 16);
      m.ints[i]   = 0x00010003;
      if (!(c.loops_defined & ((uint32_t)1 << at)))
         c.loops[at] = m.ints[i];
   }
   for (i = 0; i < 16; i++)
      for (j = 0; j < 4; j++)
      {
         m.inputs[i][j] = rng_float(0.25f, 2.0f);
         if (i < 8)
            m.textures[i][j] = rng_float(0.25f, 2.0f);
      }
   if (c.vertex)
      for (i = 0; i < c.element_count; i++)
      {
         uint32_t *fetch = &c.code[c.elements[i].address * 3];
         value = machine_slot(&m, tokens, 0, c.elements[i].usage,
               c.elements[i].index, &mask);
         CHECK(value && (fetch[0] & 0x07F8001Fu) == 0x05F80000u);
         fetch[1] |= (uint32_t)38 << 16;
         fetch[2]  = (c.element_count * 4) | ((uint32_t)(i * 4) << 8);
         memcpy(&vertex_floats[i * 4], value, 16);
      }
   else
      for (i = 0; i < c.interpolator_count; i++)
      {
         /* One the console's has and the PC's dropped is not read */
         value = machine_slot(&m, tokens, 0, c.interpolators[i].usage,
               c.interpolators[i].index, &mask);
         if (value)
            memcpy(registers[c.interpolators[i].reg], value, 16);
      }
   if (!c.vertex && ((c.control >> 18) & 1))
   {
      /* The pixel's position, and the facing as its sign */
      float facing = rng() & 1 ? 1.0f : -1.0f;
      for (j = 0; j < 4; j++)
      {
         m.pixel[j] = rng_float(0.5f, 700.0f);
         m.face[j]  = facing;
      }
      memcpy(registers[(c.sampling >> 8) & 0xFF], m.pixel, 16);
      if (m.face[0] < 0.0f)
         registers[(c.sampling >> 8) & 0xFF][0] = -m.pixel[0];
   }
   fetches_as_sums(c.code, c.code_words);
   CHECK(xenos_shader_bridge_run(c.code, c.code_words, c.vertex,
            &constants[0][0], &registers[0][0], vertex_floats,
            c.element_count * 4, &exports[0][0], export_masks, c.loops,
            NULL));
   machine_run(&m, tokens);
   for (i = 0; i <= (c.vertex ? c.interpolator_count : 0); i++)
   {
      const float *got;
      unsigned got_mask;
      if (!c.vertex)
      {
         value    = m.colors[0];
         mask     = &m.color_masks[0];
         got      = exports[0];
         got_mask = export_masks[0];
      }
      else if (i == c.interpolator_count)
      {
         value    = machine_slot(&m, tokens, 1, XENOS_SHADER_USAGE_POSITION,
               0, &mask);
         got      = exports[62];
         got_mask = export_masks[62];
      }
      else
      {
         value    = machine_slot(&m, tokens, 1, c.interpolators[i].usage,
               c.interpolators[i].index, &mask);
         got      = exports[c.interpolators[i].reg];
         got_mask = export_masks[c.interpolators[i].reg];
      }
      if (!value)
         continue;
      for (j = 0; j < 4; j++)
         if ((*mask & got_mask) & (1u << j))
         {
            if (value[j] != value[j] || fabs(value[j]) > 1e6f)
               continue;
            if (fabs(value[j] - got[j]) <= 2e-3f * (1.0f + fabs(value[j])))
               (*same)++;
            else
               (*other)++;
         }
   }
   free(c.code);
}

/* A container from elsewhere: whether describing its microcode over
 * again gives the description it came with. */
static int container_file(const char *path)
{
   static unsigned char bytes[65536];
   size_t size;
   int same;
   FILE *file = fopen(path, "rb");
   CHECK(file);
   size = fread(bytes, 1, sizeof(bytes), file);
   fclose(file);
   same = container_rebuilt(bytes, size, 0, path);
   printf("%s %s\n", same ? "same   " : "differs", path);
   return same;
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
   undecided   = 0;
   before      = compared;
   for (i = 0; i < 8; i++)
      run_both(tokens, count, path);
   lenient     = 0;
   printf("%s %s: %u components the same, %u not, %u hang on a last bit\n",
         differences ? "differs" : "same   ", path, compared - before,
         differences, undecided);
}

static unsigned random_programs = 4000;

int main(int argc, char **argv)
{
   unsigned i;
   /* --random <programs> [seed]: more of them, or others */
   if (argc >= 3 && !strcmp(argv[1], "--random"))
   {
      random_programs = (unsigned)strtoul(argv[2], NULL, 0);
      if (argc > 3)
         rng_state    = (uint32_t)strtoul(argv[3], NULL, 0) | 1;
      argc            = 1;
   }
   if (argc == 4 && !strcmp(argv[1], "--pair"))
   {
      static uint32_t tokens[16384];
      static unsigned char bytes[65536];
      unsigned same = 0, other = 0;
      size_t count, size;
      FILE *file = fopen(argv[2], "rb");
      CHECK(file);
      count = fread(tokens, 4, sizeof(tokens) / 4, file);
      fclose(file);
      file = fopen(argv[3], "rb");
      CHECK(file);
      size = fread(bytes, 1, sizeof(bytes), file);
      fclose(file);
      for (i = 0; i < 8; i++)
         pair_program(tokens, count, bytes, size, &same, &other);
      printf("%s %s: %u components the same, %u not\n",
            other ? "differs" : "same   ", argv[3], same, other);
      return 0;
   }
   if (argc > 2 && !strcmp(argv[1], "--containers"))
   {
      unsigned same = 0;
      for (i = 2; i < (unsigned)argc; i++)
         same += (unsigned)container_file(argv[i]);
      printf("%u of %u described the same\n", same, (unsigned)argc - 2);
      return 0;
   }
   if (argc > 1)
   {
      for (i = 1; i < (unsigned)argc; i++)
         file_program(argv[i]);
      return 0;
   }
   for (i = 0; i < random_programs; i++)
   {
      int vertex     = (int)(i & 1);
      unsigned major = 2 + ((i >> 1) & 1);
      random_program(vertex, major,
            i % 16 == 5 ? 60 + rng() % 60 : 4 + rng() % 28, (int)((i >> 2) & 1));
      run_both(program, program_length,
            vertex ? "vertex program" : "pixel program");
   }
   texture_program();
   gradient_program();
   overlapping_gradient_program();
   short_programs();
   console_programs();
   export_program();
   branch_and_kill_programs();
   fetch_kinds_program();
   sincos_program();
   loop_program();
   counted_loop_programs();
   made_constant_program();
   refused_program();
   printf("PASS: %u Direct3D 9 programs, %u components the same from "
         "Xenia's interpreter\n", programs, compared);
   return 0;
}
