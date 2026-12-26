/* Direct3D 9 token streams to Xenos microcode. C89.
 *
 * What is laid out the way the console's own compiler lays it out
 * (vertex fetches left for Direct3D to fill in, a fetch never followed
 * by its reader in one exec, the empty instruction at the end) is so
 * because shaders that compiler built were looked at; see README.md.
 *
 * A rep with a literal count is a loop of the console's own, on an int
 * constant the container defines; past 255 turns, which one constant
 * cannot count, its instructions are written out that many times.
 *
 * A branch on a bool constant is a jump in the control flow, over what
 * it does not run; a branch on a comparison is predicated instructions.
 *
 * Not translated, and refused by name: a loop whose count is not a
 * literal, loop-counter addressing, a bool the program defines itself,
 * vFace, texture fetches with a bias, a level or gradients. */
/* The gradient fetch is the console compiler's too: ddx and ddy built
 * with it were looked at. */
#include "xenos_shader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* D3DSHADER_INSTRUCTION_OPCODE_TYPE */
enum
{
   XS_D3D9_NOP = 0, XS_D3D9_MOV, XS_D3D9_ADD, XS_D3D9_SUB, XS_D3D9_MAD,
   XS_D3D9_MUL, XS_D3D9_RCP, XS_D3D9_RSQ, XS_D3D9_DP3, XS_D3D9_DP4,
   XS_D3D9_MIN, XS_D3D9_MAX, XS_D3D9_SLT, XS_D3D9_SGE, XS_D3D9_EXP,
   XS_D3D9_LOG,
   XS_D3D9_LRP = 18, XS_D3D9_FRC = 19,
   XS_D3D9_DCL = 31, XS_D3D9_POW = 32,
   XS_D3D9_ABS = 35, XS_D3D9_NRM = 36, XS_D3D9_SINCOS = 37,
   XS_D3D9_REP = 38, XS_D3D9_ENDREP = 39, XS_D3D9_IF = 40, XS_D3D9_IFC = 41,
   XS_D3D9_TEXKILL = 65,
   XS_D3D9_ELSE = 42, XS_D3D9_ENDIF = 43, XS_D3D9_MOVA = 46,
   XS_D3D9_DEFB = 47, XS_D3D9_DEFI = 48,
   XS_D3D9_TEX = 66, XS_D3D9_TEXLDL = 95,
   XS_D3D9_TEXLDD = 93, XS_D3D9_LOOP = 27, XS_D3D9_ENDLOOP = 29,
   XS_D3D9_BREAK = 44, XS_D3D9_BREAKC = 45,
   XS_D3D9_SETP = 94, XS_D3D9_BREAKP = 96,
   XS_D3D9_CALL = 25, XS_D3D9_CALLNZ = 26, XS_D3D9_RET = 28,
   XS_D3D9_LABEL = 30,
   XS_D3D9_DEF = 81,
   XS_D3D9_CMP = 88,
   XS_D3D9_DP2ADD = 90, XS_D3D9_DSX = 91, XS_D3D9_DSY = 92,
   XS_D3D9_COMMENT = 0xFFFE, XS_D3D9_END = 0xFFFF
};

/* D3DSHADER_PARAM_REGISTER_TYPE */
enum
{
   XS_D3D9_TEMP = 0, XS_D3D9_INPUT, XS_D3D9_CONST, XS_D3D9_TEXTURE,
   XS_D3D9_RASTOUT, XS_D3D9_ATTROUT, XS_D3D9_OUTPUT, XS_D3D9_CONSTINT,
   XS_D3D9_CONSTBOOL = 14, XS_D3D9_LOOPCOUNT = 15, XS_D3D9_MISC = 17,
   XS_D3D9_LABELS = 18, XS_D3D9_PREDICATE = 19,
   XS_D3D9_COLOROUT = 8, XS_D3D9_DEPTHOUT = 9, XS_D3D9_SAMPLER = 10
};

/* Xenos ALU operations (xenia/gpu/ucode.h has what each does). */
enum
{
   XS_V_ADD = 0, XS_V_MUL = 1, XS_V_MAX = 2, XS_V_MIN = 3, XS_V_SEQ = 4,
   XS_V_SGT = 5, XS_V_SGE = 6, XS_V_SNE = 7, XS_V_FRC = 8, XS_V_MAD = 11,
   XS_V_CNDEQ = 12, XS_V_CNDGE = 13, XS_V_DP4 = 15, XS_V_DP3 = 16, XS_V_DP2ADD = 17,
   XS_V_CUBE = 18, XS_V_KILL_GT = 25, XS_V_MAXA = 29
};
enum
{
   XS_S_MAX = 5, XS_S_SGE = 9, XS_S_FRC = 11, XS_S_RCPC = 17,
   XS_S_SEQ = 7, XS_S_SETP_NE = 28, XS_S_EXP = 14, XS_S_LOG = 16, XS_S_RCP = 19, XS_S_RSQ = 22,
   XS_S_ADD = 0, XS_S_MUL = 2, XS_S_MIN = 6, XS_S_SUB = 25,
   /* Of a constant and a register, the one after each for an odd one */
   XS_S_MULC = 42, XS_S_ADDC = 44, XS_S_SUBC = 46,
   XS_S_SIN = 48, XS_S_COS = 49, XS_S_RETAIN_PREV = 50
};

#define XS_EXPORT_POSITION 62
#define XS_EXPORT_POINT_SIZE 63      /* its first component */
#define XS_EXPORT_DEPTH    61
#define XS_NO_REGISTER     0xFF
#define XS_MAX_REGISTERS   64
#define XS_MAX_INSTRUCTIONS 4000
#define XS_MAX_DEPTH       8
#define XS_MAX_LOOPS       4
#define XS_MAX_CALLS       4          /* one in another */
#define XS_MAX_TOKENS      (1u << 20)  /* with every call written out */
/* texldd's five and a predicate */
#define XS_MAX_PARAMETERS  6
/* Fetch operations: a texture's texels, a register's screen gradients */
#define XS_FETCH_TEXTURE   1
#define XS_FETCH_GRADIENTS 18
#define XS_FETCH_SET_LOD   24
#define XS_FETCH_SET_ACROSS 25
#define XS_FETCH_SET_DOWN  26

/* How a texture is fetched */
#define XS_TEXTURE_PLAIN     0
#define XS_TEXTURE_PROJECTED 1
#define XS_TEXTURE_BIASED    2
#define XS_TEXTURE_LOD       3
#define XS_TEXTURE_GRADIENTS 4

/* D3DSAMPLER_TEXTURE_TYPE */
#define XS_SAMPLER_2D     2
#define XS_SAMPLER_CUBE   3
#define XS_SAMPLER_VOLUME 4
/* Operands copied out of constants, then a result */
#define XS_SCRATCH_COUNT   4

/* What an instruction needs allocated before it */
#define XS_ALLOC_POSITION  1
#define XS_ALLOC_PARAMS    2

/* What a constant's number is relative to: the bits an instruction has
 * for it. The two highest say which of its constants are */
#define XS_BY_A0   7
#define XS_BY_LOOP 6

typedef struct xs_operand
{
   unsigned char is_constant;
   unsigned char index;
   unsigned char swizzle[4];
   unsigned char negate;
   unsigned char absolute;
   unsigned char relative;   /* a constant, XS_BY_* added to its number */
} xs_operand_t;

/* A parameter of a Direct3D 9 instruction */
typedef struct xs_parameter
{
   uint32_t token;
   uint32_t relative;        /* the register its number is relative to */
   unsigned char has_relative;
} xs_parameter_t;

typedef struct xs_loop
{
   size_t start;
   uint32_t left;             /* turns still to write out, or 0 */
   unsigned char constant;    /* the int constant a real one counts by */
   unsigned char is_real;     /* the console's own, not written out */
   unsigned char has_counter; /* a loop, with aL; not a rep */
   unsigned char breaks;      /* its turns run by a level of their own */
   unsigned level;            /* and which */
} xs_loop_t;

/* What stands in the list of instructions for a loop's two ends */
#define XS_LOOP_START 1
#define XS_LOOP_END   2
/* And for a branch on a bool: the jump past what it does not run, the
 * jump from the end of that over its else, and where they land */
#define XS_IF_START   3
#define XS_IF_ELSE    4
#define XS_IF_END     5

typedef struct xs_target
{
   unsigned char is_export;
   unsigned char index;
   unsigned char mask;
   unsigned char saturate;
} xs_target_t;

typedef struct xs_instruction
{
   uint32_t words[3];
   unsigned char is_fetch;
   unsigned char is_vertex_fetch;
   unsigned char alloc;
   unsigned char predicated;
   unsigned char sets_predicate;
   unsigned char interpolator; /* exported to, or XS_NO_REGISTER */
   unsigned char marker;       /* XS_LOOP_*, XS_IF_*: no instruction */
   unsigned char constant;     /* its loop's int, its branch's bool */
   unsigned char barrier;      /* stays where it is, and others by it */
   unsigned char serialize;    /* waits for the fetches before it */
   unsigned char breaks;       /* XS_LOOP_END: where the predicate is not */
   unsigned char if_not;       /* XS_IF_START: where its bool is not set */
} xs_instruction_t;

typedef struct xs_context
{
   xenos_shader_t *shader;
   xs_instruction_t *list;
   unsigned count;
   unsigned capacity;
   unsigned major;
   unsigned scratch;         /* the first of XS_SCRATCH_COUNT */
   unsigned allocated;       /* XS_ALLOC_* already asked for */
   unsigned highest;         /* register used */
   unsigned levels;          /* a register for each depth of if */
   unsigned depth;
   unsigned predicating;
   unsigned address_copy;    /* what mova was given */
   unsigned address_component; /* of it in a0, or 4 */
   unsigned predicate;       /* p0, ones and zeros, or XS_NO_REGISTER */
   unsigned predicate_held;  /* what a predicated instruction made, and
                              * after it whether an output is written */
   unsigned loop_depth;
   xs_loop_t loops[XS_MAX_LOOPS];
   uint32_t ints[16];         /* turns, start and step, as the console's */
   uint32_t int_turns[16];
   unsigned char int_defined[16];
   uint32_t ints_given;       /* a bit for each the program is given */
   unsigned char int_constant[16]; /* the console's, or XS_NO_REGISTER */
   unsigned char branches[32]; /* each open one: whether on a bool */
   unsigned branch_depth;
   unsigned pixel_position;  /* its register, or XS_NO_REGISTER */
   unsigned face;            /* vFace's register, or XS_NO_REGISTER */
   unsigned made_constant;   /* a float constant of the tool's own */
   unsigned char wants_face;
   unsigned char wants_cube;
   unsigned char sampler_kind[32];
   uint32_t constants_named[8]; /* a bit for each the program reads */
   unsigned real;            /* instructions that are not markers */
   unsigned char temp_map[32];
   unsigned char input_map[16];
   unsigned char texture_map[8];
   unsigned char output_map[16];
   unsigned char attr_map[2];
   unsigned char fog_map;    /* oFog's interpolator */
   unsigned char texcrd_map[8];
   int failed;
} xs_context_t;

static void xs_fail(xs_context_t *ctx, const char *what, unsigned value)
{
   if (ctx->failed)
      return;
   ctx->failed = 1;
   sprintf(ctx->shader->error, "%.96s (%u)", what, value);
}

static xs_instruction_t *xs_append(xs_context_t *ctx)
{
   static xs_instruction_t dropped;
   xs_instruction_t *made;
   if (ctx->real >= XS_MAX_INSTRUCTIONS || ctx->count >= 4 * XS_MAX_INSTRUCTIONS)
   {
      xs_fail(ctx, "program too long to address", ctx->count);
      memset(&dropped, 0, sizeof(dropped));
      return &dropped;
   }
   if (ctx->count == ctx->capacity)
   {
      unsigned capacity      = ctx->capacity ? ctx->capacity * 2 : 64;
      xs_instruction_t *list = (xs_instruction_t*)realloc(ctx->list,
            capacity * sizeof(*list));
      if (!list)
      {
         xs_fail(ctx, "out of memory", ctx->count);
         memset(&dropped, 0, sizeof(dropped));
         return &dropped;
      }
      ctx->list     = list;
      ctx->capacity = capacity;
   }
   made = &ctx->list[ctx->count++];
   memset(made, 0, sizeof(*made));
   made->predicated   = (unsigned char)ctx->predicating;
   made->interpolator = XS_NO_REGISTER;
   ctx->real++;
   return made;
}

static void xs_touch(xs_context_t *ctx, unsigned index)
{
   if (index > ctx->highest)
      ctx->highest = index;
}

/* Two bits a component, each the distance from its own place. */
static uint32_t xs_swizzle(const xs_operand_t *operand)
{
   unsigned i;
   uint32_t bits = 0;
   for (i = 0; i < 4; i++)
      bits |= (uint32_t)((operand->swizzle[i] - i) & 3) << (2 * i);
   return bits;
}

static xs_operand_t xs_temporary(unsigned index)
{
   unsigned i;
   xs_operand_t operand;
   memset(&operand, 0, sizeof(operand));
   operand.index = (unsigned char)index;
   for (i = 0; i < 4; i++)
      operand.swizzle[i] = (unsigned char)i;
   return operand;
}

/* @operand with one component in every place, as a scalar
 * operation's left-hand side (taken from the fourth) wants it. */
static xs_operand_t xs_replicated(const xs_operand_t *operand,
      unsigned component)
{
   unsigned i;
   xs_operand_t made = *operand;
   for (i = 0; i < 4; i++)
      made.swizzle[i] = operand->swizzle[component];
   return made;
}

static xs_target_t xs_register_target(unsigned index, unsigned mask)
{
   xs_target_t target;
   target.is_export = 0;
   target.index     = (unsigned char)index;
   target.mask      = (unsigned char)mask;
   target.saturate  = 0;
   return target;
}

/* One ALU instruction with a vector operation, or with a scalar one
 * (@scalar other than XS_S_RETAIN_PREV) that reads @s3. */
static void xs_alu(xs_context_t *ctx, unsigned vector, unsigned scalar,
      const xs_target_t *target, const xs_operand_t *s1,
      const xs_operand_t *s2, const xs_operand_t *s3)
{
   unsigned i;
   unsigned absolute_constants = 0;
   unsigned relative_constants = 0;
   unsigned plain_constants    = 0;
   const xs_operand_t *operands[3];
   uint32_t swizzles           = 0;
   uint32_t registers          = 0;
   uint32_t negates            = 0;
   uint32_t selects            = 0;
   int is_scalar               = scalar != XS_S_RETAIN_PREV;
   xs_instruction_t *made      = xs_append(ctx);
   operands[0]                 = s1;
   operands[1]                 = s2 ? s2 : s1;
   operands[2]                 = s3 ? s3 : s1;
   for (i = 0; i < 3; i++)
   {
      const xs_operand_t *operand = operands[i];
      unsigned shift              = 8 * (2 - i);
      unsigned index              = operand->index;
      if (operand->is_constant)
      {
         absolute_constants |= operand->absolute;
         if (operand->relative)
         {
            if (relative_constants && relative_constants != operand->relative)
               xs_fail(ctx, "a0 and aL in one instruction", 0);
            relative_constants = operand->relative;
         }
         else
            plain_constants    = 1;
      }
      else
      {
         xs_touch(ctx, index);
         selects                 |= (uint32_t)1 << (31 - i);
         if (operand->absolute)
            index |= 0x80;
      }
      swizzles  |= xs_swizzle(operand) << shift;
      registers |= (uint32_t)index << shift;
      negates   |= (uint32_t)operand->negate << (26 - i);
   }
   if (target->is_export)
   {
      /* A point's size goes with the position */
      unsigned needs = target->index == XS_EXPORT_POSITION
            || target->index == XS_EXPORT_POINT_SIZE
         ? XS_ALLOC_POSITION : XS_ALLOC_PARAMS;
      made->alloc    = (unsigned char)(needs & ~ctx->allocated);
      ctx->allocated |= needs;
      if (ctx->shader->is_vertex && target->index < XENOS_SHADER_MAX_SLOTS)
         made->interpolator = target->index;
   }
   else
      xs_touch(ctx, target->index);
   /* One bit says which register every relative constant is relative
    * to, and the two others which of the constants are */
   if (relative_constants && plain_constants)
      xs_fail(ctx, "relative and plain constants in one instruction", 0);
   if (relative_constants)
      negates |= (uint32_t)relative_constants << 29;
   made->words[0] = target->index
      | ((uint32_t)absolute_constants << 7)
      | ((uint32_t)target->index << 8)
      | ((uint32_t)target->is_export << 15)
      | ((uint32_t)(is_scalar ? 0 : target->mask) << 16)
      | ((uint32_t)(is_scalar ? target->mask : 0) << 20)
      | ((uint32_t)target->saturate << 24)
      | ((uint32_t)target->saturate << 25)
      | ((uint32_t)scalar << 26);
   made->words[1] = swizzles | negates;
   made->words[2] = registers | ((uint32_t)vector << 24) | selects;
}

static void xs_vector(xs_context_t *ctx, unsigned vector,
      const xs_target_t *target, const xs_operand_t *s1,
      const xs_operand_t *s2, const xs_operand_t *s3)
{
   xs_alu(ctx, vector, XS_S_RETAIN_PREV, target, s1, s2, s3);
}

static void xs_scalar(xs_context_t *ctx, unsigned scalar,
      const xs_target_t *target, const xs_operand_t *operand)
{
   xs_operand_t source = xs_replicated(operand, 0);
   xs_alu(ctx, XS_V_MAX, scalar, target, &source, &source, &source);
}

/* Whether every component @mask takes of @operand is the same one:
 * then the scalar half of an instruction can make them, which leaves
 * its vector half to another (xs_pair). */
static int xs_uniform(const xs_operand_t *operand, unsigned mask,
      xs_operand_t *one)
{
   unsigned i;
   unsigned first = 4;
   for (i = 0; i < 4; i++)
      if (mask & (1u << i))
      {
         if (first == 4)
            first = operand->swizzle[i];
         else if (operand->swizzle[i] != first)
            return 0;
      }
   if (first == 4)
      return 0;
   *one = *operand;
   for (i = 0; i < 4; i++)
      one->swizzle[i] = (unsigned char)first;
   return 1;
}

/* A register's number for a D3D9 temporary, handed out as they come */
static unsigned xs_temp(xs_context_t *ctx, unsigned index)
{
   if (index >= 32 || ctx->temp_map[index] == XS_NO_REGISTER)
   {
      xs_fail(ctx, "temporary register out of range", index);
      return 0;
   }
   return ctx->temp_map[index];
}

/* A source parameter. A constant that has to be read by its absolute
 * value, which a Xenos instruction can only ask of all its constants
 * at once, is copied into scratch register @slot first. */
static xs_operand_t xs_source(xs_context_t *ctx,
      const xs_parameter_t *parameter, unsigned slot)
{
   unsigned i;
   xs_operand_t operand;
   uint32_t token    = parameter->token;
   unsigned type     = ((token >> 28) & 7) | ((token >> 8) & 0x18);
   unsigned index    = token & 0x7FF;
   unsigned modifier = (token >> 24) & 0xF;
   memset(&operand, 0, sizeof(operand));
   for (i = 0; i < 4; i++)
      operand.swizzle[i] = (unsigned char)((token >> (16 + 2 * i)) & 3);
   switch (modifier)
   {
      case 0:
         break;
      case 1:
         operand.negate = 1;
         break;
      case 11:
         operand.absolute = 1;
         break;
      case 12:
         operand.absolute = 1;
         operand.negate   = 1;
         break;
      default:
         xs_fail(ctx, "source modifier is not translated", modifier);
   }
   switch (type)
   {
      case XS_D3D9_TEMP:
         operand.index = (unsigned char)xs_temp(ctx, index);
         break;
      case XS_D3D9_INPUT:
         if (index >= 16 || ctx->input_map[index] == XS_NO_REGISTER)
            xs_fail(ctx, "input register is not declared", index);
         else
            operand.index = ctx->input_map[index];
         break;
      case XS_D3D9_TEXTURE:
         if (     ctx->shader->is_vertex || index >= 8
               || ctx->texture_map[index] == XS_NO_REGISTER)
            xs_fail(ctx, "texture coordinate register is not declared",
                  index);
         else
            operand.index = ctx->texture_map[index];
         break;
      case XS_D3D9_MISC:
         /* vPos: the register has it under a sign that says something
          * else, so it is read by its absolute value */
         if (index == 1 && ctx->face != XS_NO_REGISTER)
         {
            /* vFace: one above or below zero, worked out once */
            operand.index = (unsigned char)ctx->face;
            for (i = 0; i < 4; i++)
               operand.swizzle[i] = 0;
         }
         else if (index || ctx->pixel_position == XS_NO_REGISTER
               || modifier == 11 || modifier == 12)
            xs_fail(ctx, "only vPos, as it is, and vFace are translated",
                  index);
         else
         {
            operand.index    = (unsigned char)ctx->pixel_position;
            operand.absolute = 1;
         }
         break;
      case XS_D3D9_CONST:
         if (index > 255)
            xs_fail(ctx, "float constant out of range", index);
         operand.is_constant = 1;
         operand.index       = (unsigned char)index;
         break;
      default:
         xs_fail(ctx, "source register type is not translated", type);
   }
   if (parameter->has_relative)
   {
      uint32_t relative = parameter->relative;
      unsigned by       = ((relative >> 28) & 7) | ((relative >> 8) & 0x18);
      if (type != XS_D3D9_CONST || !ctx->shader->is_vertex)
         xs_fail(ctx, "only float constants are addressed relatively",
               type);
      else if (by == XS_D3D9_LOOPCOUNT)
      {
         /* aL is that of the innermost loop with one. The console's is
          * that of its innermost loop of either kind */
         unsigned depth = ctx->loop_depth;
         while (depth && !ctx->loops[depth - 1].is_real)
            depth--;
         if (!depth || !ctx->loops[depth - 1].has_counter)
            xs_fail(ctx, "aL inside a rep, or outside a loop", depth);
         operand.relative = XS_BY_LOOP;
      }
      else if (by != XS_D3D9_TEXTURE /* a0 in a vertex shader */
            || ctx->address_copy == XS_NO_REGISTER)
         xs_fail(ctx, "addressing by a register that is not a0 or aL", by);
      else
      {
         /* a0 has one component here: the one this constant goes by */
         unsigned component = (relative >> 16) & 3;
         if (ctx->address_component != component)
         {
            xs_operand_t from = xs_temporary(ctx->address_copy);
            xs_target_t into  = xs_register_target(ctx->scratch + 3, 0xF);
            for (i = 0; i < 4; i++)
               from.swizzle[i] = (unsigned char)component;
            xs_vector(ctx, XS_V_MAXA, &into, &from, &from, NULL);
            ctx->address_component = component;
         }
         operand.relative = XS_BY_A0;
      }
   }
   if (operand.is_constant && (operand.absolute || operand.relative))
   {
      xs_operand_t plain = operand;
      xs_target_t copy   = xs_register_target(ctx->scratch + slot, 0xF);
      plain.negate       = 0;
      plain.absolute     = 0;
      for (i = 0; i < 4; i++)
         plain.swizzle[i] = (unsigned char)i;
      xs_vector(ctx, XS_V_MAX, &copy, &plain, &plain, NULL);
      /* Out of the constants, the register can be read by its
       * absolute value itself */
      operand.is_constant = 0;
      operand.relative    = 0;
      operand.index       = (unsigned char)(ctx->scratch + slot);
   }
   return operand;
}

static xs_target_t xs_destination(xs_context_t *ctx, uint32_t token)
{
   xs_target_t target;
   unsigned type     = ((token >> 28) & 7) | ((token >> 8) & 0x18);
   unsigned index    = token & 0x7FF;
   unsigned modifier = (token >> 20) & 0xF;
   unsigned found    = XS_NO_REGISTER;
   memset(&target, 0, sizeof(target));
   target.mask       = (unsigned char)((token >> 16) & 0xF);
   target.saturate   = (unsigned char)(modifier & 1);
   /* Partial precision and centroid change nothing here */
   if (token & (1u << 13))
      xs_fail(ctx, "a destination addressed relatively", index);
   switch (type)
   {
      case XS_D3D9_TEMP:
         target.index = (unsigned char)xs_temp(ctx, index);
         return target;
      case XS_D3D9_RASTOUT:
         if (index == 0)
            found = XS_EXPORT_POSITION;
         else if (index == 1)
            found = ctx->fog_map;
         else if (index == 2)
            found = XS_EXPORT_POINT_SIZE;
         /* oFog and oPts are one number each */
         if (index)
            target.mask &= 1;
         break;
      case XS_D3D9_ATTROUT:
         if (index < 2)
            found = ctx->attr_map[index];
         break;
      case XS_D3D9_OUTPUT:
         if (ctx->major >= 3 && index < 16)
            found = ctx->output_map[index];
         else if (ctx->major < 3 && index < 8)
            found = ctx->texcrd_map[index];
         break;
      case XS_D3D9_COLOROUT:
         if (index < 4)
         {
            found                      = index;
            ctx->shader->color_mask   |= 1u << index;
         }
         break;
      case XS_D3D9_DEPTHOUT:
         /* One number, whatever the mask says: its first component, as
          * the console compiler writes it */
         found                     = XS_EXPORT_DEPTH;
         target.mask              &= 1;
         if (!target.mask)
            xs_fail(ctx, "a depth without its first component", token);
         ctx->shader->writes_depth = 1;
         break;
      default:
         break;
   }
   if (found == XS_NO_REGISTER)
      xs_fail(ctx, "destination register is not translated",
            (type << 16) | index);
   if (found == XS_EXPORT_POSITION)
      ctx->shader->writes_position = 1;
   if (found == XS_EXPORT_POINT_SIZE)
   {
      ctx->shader->writes_point_size = 1;
      target.mask                   &= 1;
      if (!target.mask)
         xs_fail(ctx, "a point's size without its first component", token);
   }
   target.is_export = 1;
   target.index     = (unsigned char)found;
   return target;
}

/* A fetch reads a register as it is: @source in one, copied if need be */
static xs_operand_t xs_fetch_source(xs_context_t *ctx,
      const xs_operand_t *source, unsigned slot)
{
   unsigned i;
   xs_operand_t made = *source;
   if (made.is_constant || made.negate || made.absolute)
   {
      xs_target_t copy = xs_register_target(ctx->scratch + slot, 0xF);
      xs_operand_t all = made;
      for (i = 0; i < 4; i++)
         all.swizzle[i] = (unsigned char)i;
      xs_vector(ctx, XS_V_MAX, &copy, &all, &all, NULL);
      made.is_constant = 0;
      made.negate      = 0;
      made.absolute    = 0;
      made.index       = (unsigned char)(ctx->scratch + slot);
   }
   return made;
}

/* A texture-unit fetch of @operation into register @into, from the
 * @x and @y components of @source. The words are the console
 * compiler's own for a 2D texture: every filter as the sampler has
 * it, the level computed in a pixel shader. */
static void xs_fetch(xs_context_t *ctx, unsigned operation, unsigned into,
      const xs_operand_t *source, unsigned x, unsigned y, unsigned sampler)
{
   xs_instruction_t *made = xs_append(ctx);
   made->is_fetch         = 1;
   xs_touch(ctx, source->index);
   xs_touch(ctx, into);
   made->words[0]         = operation
      | ((uint32_t)source->index << 5)
      | ((uint32_t)into << 12)
      | (1u << 19)
      | ((uint32_t)sampler << 20)
      | ((uint32_t)x << 26) | ((uint32_t)y << 28) | ((uint32_t)x << 30);
   made->words[1]         = ctx->shader->is_vertex
      ? 0x0F1FF688u : 0x1F1FF688u;
   made->words[2]         = 0x4000;
}

/* The tool's own constant, one component of it in every place */
static xs_operand_t xs_made_constant(const xs_context_t *ctx,
      unsigned component)
{
   unsigned i;
   xs_operand_t operand;
   memset(&operand, 0, sizeof(operand));
   operand.is_constant = 1;
   operand.index       = (unsigned char)ctx->made_constant;
   for (i = 0; i < 4; i++)
      operand.swizzle[i] = (unsigned char)component;
   return operand;
}

/* What the next texture fetch goes by besides its coordinates: a level
 * or a gradient. */
static void xs_fetch_setting(xs_context_t *ctx, unsigned operation,
      const xs_operand_t *source, unsigned x, unsigned y, unsigned z)
{
   xs_fetch(ctx, operation, 0, source, x, y, 0);
   if (!ctx->failed)
   {
      xs_instruction_t *made = &ctx->list[ctx->count - 1];
      made->words[0]  = (made->words[0] & 0x3FFFFFFFu) | ((uint32_t)z << 30);
      made->words[1]  = 0x0F1FFFFFu;
      made->words[2]  = 0;
   }
}

/* @gradients are the coordinates' change across and down, for
 * XS_TEXTURE_GRADIENTS. */
static void xs_texture_fetch(xs_context_t *ctx, const xs_target_t *target,
      const xs_operand_t *coordinates, unsigned sampler, unsigned how,
      const xs_parameter_t *gradients)
{
   xs_operand_t source, given;
   unsigned i, kind;
   int direct          = !target->is_export && target->mask == 0xF
      && !target->saturate;
   unsigned into       = direct ? target->index : ctx->scratch + 3;
   if (sampler >= 16)
   {
      xs_fail(ctx, "sampler out of range", sampler);
      return;
   }
   if (ctx->shader->is_vertex && how != XS_TEXTURE_LOD)
   {
      xs_fail(ctx, "a vertex shader's texture fetch that is no texldl",
            sampler);
      return;
   }
   kind   = ctx->sampler_kind[sampler] ? ctx->sampler_kind[sampler]
      : XS_SAMPLER_2D;
   source = xs_fetch_source(ctx, coordinates, 0);
   given  = source;
   if (how == XS_TEXTURE_PROJECTED)
   {
      /* Each coordinate over the fourth */
      xs_target_t one      = xs_register_target(ctx->scratch + 1, 1);
      xs_target_t over     = xs_register_target(ctx->scratch + 2, 7);
      xs_operand_t fourth  = xs_replicated(&source, 3);
      xs_operand_t inverse = xs_temporary(ctx->scratch + 1);
      inverse              = xs_replicated(&inverse, 0);
      xs_scalar(ctx, XS_S_RCP, &one, &fourth);
      xs_vector(ctx, XS_V_MUL, &over, &inverse, &source, NULL);
      source               = xs_temporary(ctx->scratch + 2);
   }
   if (kind == XS_SAMPLER_CUBE)
   {
      /* The console fetches a cube by a face and where on it: the cube
       * operation gives t, s, twice the major axis and the face, and
       * s and t over that plus one and a half are what the fetch
       * takes, as the console compiler writes it */
      xs_target_t faces    = xs_register_target(ctx->scratch + 1, 0xF);
      xs_target_t face     = xs_register_target(ctx->scratch + 2, 4);
      xs_target_t inverse  = xs_register_target(ctx->scratch + 2, 1);
      xs_target_t place    = xs_register_target(ctx->scratch + 2, 3);
      xs_operand_t first   = source;
      xs_operand_t second  = source;
      xs_operand_t made    = xs_temporary(ctx->scratch + 1);
      xs_operand_t of      = xs_temporary(ctx->scratch + 2);
      xs_operand_t part, half;
      static const unsigned char zzxy[4] = { 2, 2, 0, 1 };
      static const unsigned char yxzz[4] = { 1, 0, 2, 2 };
      for (i = 0; i < 4; i++)
      {
         first.swizzle[i]  = source.swizzle[zzxy[i]];
         second.swizzle[i] = source.swizzle[yxzz[i]];
      }
      xs_vector(ctx, XS_V_CUBE, &faces, &first, &second, NULL);
      part                 = xs_replicated(&made, 3);
      xs_vector(ctx, XS_V_MAX, &face, &part, &part, NULL);
      part                 = xs_replicated(&made, 2);
      part.absolute        = 1;
      xs_scalar(ctx, XS_S_RCP, &inverse, &part);
      part                 = made;
      part.swizzle[0]      = 1;
      part.swizzle[1]      = 0;
      part.swizzle[2]      = 0;
      part.swizzle[3]      = 0;
      of                   = xs_replicated(&of, 0);
      half                 = xs_made_constant(ctx, 2);
      xs_vector(ctx, XS_V_MAD, &place, &part, &of, &half);
      source               = xs_temporary(ctx->scratch + 2);
   }
   if (how == XS_TEXTURE_BIASED || how == XS_TEXTURE_LOD)
      /* The level, or what is added to the one worked out: the fourth
       * coordinate */
      xs_fetch_setting(ctx, XS_FETCH_SET_LOD, &given, given.swizzle[3],
            1, 2);
   else if (how == XS_TEXTURE_GRADIENTS)
   {
      /* Both, across and then down, right before the fetch. What has to
       * be copied for it goes where the coordinates are not */
      xs_operand_t across = xs_source(ctx, &gradients[0], 1);
      xs_operand_t down   = xs_source(ctx, &gradients[1],
            kind == XS_SAMPLER_CUBE ? 0 : 2);
      across              = xs_fetch_source(ctx, &across, 1);
      down                = xs_fetch_source(ctx, &down,
            kind == XS_SAMPLER_CUBE ? 0 : 2);
      xs_fetch_setting(ctx, XS_FETCH_SET_ACROSS, &across,
            across.swizzle[0], across.swizzle[1],
            across.swizzle[kind == XS_SAMPLER_2D ? 0 : 2]);
      xs_fetch_setting(ctx, XS_FETCH_SET_DOWN, &down,
            down.swizzle[0], down.swizzle[1],
            down.swizzle[kind == XS_SAMPLER_2D ? 0 : 2]);
   }
   /* A vertex shader's samplers follow a pixel shader's 16 */
   xs_fetch(ctx, XS_FETCH_TEXTURE, into, &source, source.swizzle[0],
         source.swizzle[1], sampler + (ctx->shader->is_vertex ? 16 : 0));
   if (!ctx->failed)
   {
      /* A third coordinate where the texture has one; which of the
       * levels: the one worked out, the one set, or both */
      uint32_t *words = ctx->list[ctx->count - 1].words;
      if (kind != XS_SAMPLER_2D)
         words[0] = (words[0] & 0x3FFFFFFFu)
            | ((uint32_t)source.swizzle[2] << 30);
      words[1]    = (words[1] & 0x0FFFFFFFu)
         | (how == XS_TEXTURE_LOD ? 0x20000000u
          : how == XS_TEXTURE_BIASED ? 0x30000000u : 0x10000000u);
      words[2]    = kind == XS_SAMPLER_CUBE ? 0xC000
         : kind == XS_SAMPLER_VOLUME ? 0x8000 : 0x4000;
      if (how == XS_TEXTURE_GRADIENTS)
         words[2] |= 1;
   }
   ctx->shader->sampler_mask |= 1u << sampler;
   if (!direct)
   {
      xs_operand_t fetched = xs_temporary(into);
      xs_vector(ctx, XS_V_MAX, target, &fetched, &fetched, NULL);
   }
}
static void xs_gradients(xs_context_t *ctx, const xs_target_t *target,
      const xs_operand_t *of, int down)
{
   unsigned pair, i;
   xs_operand_t source = xs_fetch_source(ctx, of, 0);
   /* In two halves: the first does not write what the second reads */
   if (     !target->is_export && target->index == source.index
         && (target->mask & 3) && (target->mask & 12))
   {
      xs_operand_t all = xs_temporary(source.index);
      xs_target_t copy = xs_register_target(ctx->scratch, 0xF);
      xs_vector(ctx, XS_V_MAX, &copy, &all, &all, NULL);
      source.index     = (unsigned char)ctx->scratch;
   }
   for (pair = 0; pair < 2; pair++)
   {
      xs_target_t part     = *target;
      xs_operand_t fetched = xs_temporary(ctx->scratch + 3);
      part.mask           &= (unsigned char)(3u << (2 * pair));
      if (!part.mask)
         continue;
      xs_fetch(ctx, XS_FETCH_GRADIENTS, ctx->scratch + 3, &source,
            source.swizzle[2 * pair], source.swizzle[2 * pair + 1], 0);
      /* As the console compiler writes one: the third coordinate the
       * second over again, and no kind of texture */
      if (!ctx->failed)
      {
         uint32_t *words = ctx->list[ctx->count - 1].words;
         words[0] = (words[0] & 0x3FFFFFFFu)
            | ((uint32_t)source.swizzle[2 * pair + 1] << 30);
         words[2] = 0;
      }
      for (i = 0; i < 4; i++)
         fetched.swizzle[i] = (unsigned char)((i & 1 ? 2 : 0)
               + (down ? 1 : 0));
      xs_vector(ctx, XS_V_MAX, &part, &fetched, &fetched, NULL);
   }
}

/* The fetches of a vertex shader's inputs, of the vertex r0.x numbers:
 * as the console compiler leaves them, with no format, stride or
 * offset. Direct3D writes those in for the vertex declaration bound,
 * finding the fetches by the container's table of them. */
static void xs_vertex_fetches(xs_context_t *ctx)
{
   unsigned i;
   xenos_shader_t *shader = ctx->shader;
   for (i = 0; i < shader->input_count; i++)
   {
      xs_instruction_t *made          = xs_append(ctx);
      made->is_fetch                  = 1;
      made->is_vertex_fetch           = 1;
      xs_touch(ctx, shader->inputs[i].slot_register);
      /* Fetch constant 95: stream 0's */
      made->words[0]                  = 0x05F80000u
         | ((uint32_t)shader->inputs[i].slot_register << 12);
      made->words[1]                  = 0x688;
      shader->inputs[i].fetch_address = (unsigned short)(ctx->count - 1);
   }
}

static void xs_declare(xs_context_t *ctx, uint32_t usage_token,
      uint32_t token, unsigned *next_register)
{
   xenos_shader_t *shader = ctx->shader;
   unsigned type          = ((token >> 28) & 7) | ((token >> 8) & 0x18);
   unsigned index         = token & 0x7FF;
   unsigned usage         = usage_token & 0x1F;
   unsigned usage_index   = (usage_token >> 16) & 0xF;
   xenos_shader_slot_t *slot;
   switch (type)
   {
      case XS_D3D9_INPUT:
      case XS_D3D9_TEXTURE:
         if (type == XS_D3D9_TEXTURE && shader->is_vertex)
            break;
         if (     index >= (type == XS_D3D9_INPUT ? 16u : 8u)
               || shader->input_count >= XENOS_SHADER_MAX_SLOTS)
         {
            xs_fail(ctx, "too many inputs", index);
            break;
         }
         if (!shader->is_vertex && ctx->major < 3)
         {
            /* Shader model 2 names them by register: t# and v# */
            usage       = type == XS_D3D9_TEXTURE
               ? XENOS_SHADER_USAGE_TEXCOORD : XENOS_SHADER_USAGE_COLOR;
            usage_index = index;
         }
         slot                = &shader->inputs[shader->input_count++];
         slot->usage         = (unsigned char)usage;
         slot->usage_index   = (unsigned char)usage_index;
         slot->mask          = (unsigned char)((token >> 16) & 0xF);
         slot->slot_register = (unsigned char)(*next_register)++;
         if (type == XS_D3D9_INPUT)
            ctx->input_map[index]   = slot->slot_register;
         else
            ctx->texture_map[index] = slot->slot_register;
         break;
      case XS_D3D9_OUTPUT:
         if (!shader->is_vertex || ctx->major < 3 || index >= 16)
            break;
         if (usage == XENOS_SHADER_USAGE_POSITION && usage_index == 0)
            ctx->output_map[index] = XS_EXPORT_POSITION;
         else if (usage == XENOS_SHADER_USAGE_PSIZE && usage_index == 0)
            ctx->output_map[index] = XS_EXPORT_POINT_SIZE;
         else if (shader->output_count < XENOS_SHADER_MAX_SLOTS)
         {
            slot                   = &shader->outputs[shader->output_count];
            slot->usage            = (unsigned char)usage;
            slot->usage_index      = (unsigned char)usage_index;
            slot->mask             = (unsigned char)((token >> 16) & 0xF);
            slot->slot_register    = (unsigned char)shader->output_count++;
            ctx->output_map[index] = slot->slot_register;
         }
         break;
      case XS_D3D9_MISC:
         /* vFace is the sign of what vPos is in */
         if (index <= 1 && !shader->is_vertex)
            shader->reads_pixel_position = 1;
         if (index == 1 && !shader->is_vertex)
            ctx->wants_face = 1;
         break;
      case XS_D3D9_SAMPLER:
      {
         unsigned kind = (usage_token >> 27) & 0xF;
         if (     kind != XS_SAMPLER_2D && kind != XS_SAMPLER_CUBE
               && kind != XS_SAMPLER_VOLUME)
            xs_fail(ctx, "sampler of a kind that is not translated", kind);
         else if (index < 32)
         {
            ctx->sampler_kind[index] = (unsigned char)kind;
            if (kind == XS_SAMPLER_CUBE)
               ctx->wants_cube = 1;
         }
         break;
      }
      default:
         break;
   }
}

/* A shader model 2 vertex shader's outputs have no declarations: the
 * interpolators are its texture coordinates, then its colours, in the
 * order of their numbers. */
static void xs_implicit_outputs(xs_context_t *ctx, const uint32_t *tokens,
      size_t token_count)
{
   size_t at              = 1;
   unsigned written[2]    = { 0, 0 };
   int fog                = 0;
   unsigned char masks[2][8];
   unsigned kind, index;
   xenos_shader_t *shader = ctx->shader;
   memset(masks, 0, sizeof(masks));
   while (at < token_count)
   {
      uint32_t token  = tokens[at];
      unsigned opcode = token & 0xFFFF;
      unsigned length = (token >> 24) & 0xF;
      if (opcode == XS_D3D9_END)
         break;
      if (opcode == XS_D3D9_COMMENT)
      {
         at += 1 + ((token >> 16) & 0x7FFF);
         continue;
      }
      if (     length && at + 1 < token_count && opcode != XS_D3D9_DCL
            && opcode != XS_D3D9_DEF && opcode != XS_D3D9_DEFI
            && opcode != XS_D3D9_DEFB)
      {
         uint32_t dest = tokens[at + 1];
         unsigned type = ((dest >> 28) & 7) | ((dest >> 8) & 0x18);
         if (type == XS_D3D9_OUTPUT && (dest & 0x7FF) < 8)
         {
            written[0]              |= 1u << (dest & 0x7FF);
            masks[0][dest & 0x7FF]  |= (unsigned char)((dest >> 16) & 0xF);
         }
         else if (type == XS_D3D9_ATTROUT && (dest & 0x7FF) < 2)
         {
            written[1]              |= 1u << (dest & 0x7FF);
            masks[1][dest & 0x7FF]  |= (unsigned char)((dest >> 16) & 0xF);
         }
         else if (type == XS_D3D9_RASTOUT && (dest & 0x7FF) == 1)
            fog = 1;
      }
      at += 1 + length;
   }
   for (kind = 0; kind < 2; kind++)
      for (index = 0; index < (kind ? 2u : 8u); index++)
         if (written[kind] & (1u << index))
         {
            xenos_shader_slot_t *slot =
               &shader->outputs[shader->output_count];
            slot->usage         = (unsigned char)(kind
                  ? XENOS_SHADER_USAGE_COLOR : XENOS_SHADER_USAGE_TEXCOORD);
            slot->usage_index   = (unsigned char)index;
            slot->mask          = masks[kind][index];
            slot->slot_register = (unsigned char)shader->output_count++;
            if (kind)
               ctx->attr_map[index]   = slot->slot_register;
            else
               ctx->texcrd_map[index] = slot->slot_register;
         }
   if (fog)
   {
      /* The console has no fog of its own: an interpolator that a pixel
       * shader reads or does not */
      xenos_shader_slot_t *slot = &shader->outputs[shader->output_count];
      slot->usage         = XENOS_SHADER_USAGE_FOG;
      slot->usage_index   = 0;
      slot->mask          = 1;
      slot->slot_register = (unsigned char)shader->output_count++;
      ctx->fog_map        = slot->slot_register;
   }
}

/* Whether the loop whose instructions start at @at is broken out of */
/* A parameter that is p0 */
static int xs_is_predicate(uint32_t token)
{
   return (((token >> 28) & 7) | ((token >> 8) & 0x18)) == XS_D3D9_PREDICATE;
}

static int xs_loop_breaks(const uint32_t *tokens, size_t token_count,
      size_t at)
{
   unsigned nested = 0;
   while (at < token_count && (tokens[at] & 0xFFFF) != XS_D3D9_END)
   {
      unsigned opcode = tokens[at] & 0xFFFF;
      if (opcode == XS_D3D9_COMMENT)
      {
         at += 1 + ((tokens[at] >> 16) & 0x7FFF);
         continue;
      }
      if (opcode == XS_D3D9_REP || opcode == XS_D3D9_LOOP)
         nested++;
      else if (opcode == XS_D3D9_ENDREP || opcode == XS_D3D9_ENDLOOP)
      {
         if (!nested--)
            break;
      }
      else if (!nested
            && (   opcode == XS_D3D9_BREAK || opcode == XS_D3D9_BREAKC
                || opcode == XS_D3D9_BREAKP))
         return 1;
      at += 1 + ((tokens[at] >> 24) & 0xF);
   }
   return 0;
}

/* Every float constant the table in the bytecode's comment has: an
 * array that is addressed relatively is named whole there alone */
static int xs_named_by_table(xs_context_t *ctx, const uint32_t *words,
      size_t count)
{
   size_t i;
   size_t bytes = count * 4;
   uint32_t entries, first;
   if (count < 8 || words[0] != 0x42415443u)      /* CTAB */
      return 0;
   words++;
   bytes  -= 4;
   entries = words[3];
   first   = words[4];
   if ((first & 3) || first > bytes || entries > (bytes - first) / 20)
      return 0;
   for (i = 0; i < entries; i++)
   {
      const uint32_t *entry = words + first / 4 + 5 * i;
      unsigned at           = entry[1] >> 16;
      unsigned left         = entry[2] & 0xFFFF;
      if ((entry[1] & 0xFFFF) == 2)               /* floats */
         for (; left && at < 256; left--, at++)
            ctx->constants_named[at >> 5] |= (uint32_t)1 << (at & 31);
   }
   return 1;
}

/* Declarations, constants and the registers everything gets. */
static void xs_survey(xs_context_t *ctx, const uint32_t *tokens,
      size_t token_count)
{
   size_t at              = 1;
   unsigned i;
   unsigned temps         = 0;
   unsigned depth         = 0;
   unsigned deepest       = 0;
   unsigned open          = 0;
   unsigned char kinds[32];
   int addresses          = 0;
   int relative           = 0;
   int tabled             = 0;
   int predicates         = 0;
   xenos_shader_t *shader = ctx->shader;
   /* A vertex shader starts with its vertex's index in r0.x */
   unsigned next_register = shader->is_vertex ? 1 : 0;
   while (at < token_count && !ctx->failed)
   {
      uint32_t token  = tokens[at];
      unsigned opcode = token & 0xFFFF;
      unsigned length = (token >> 24) & 0xF;
      if (opcode == XS_D3D9_END)
         break;
      if (opcode == XS_D3D9_COMMENT)
      {
         size_t words = (token >> 16) & 0x7FFF;
         if (at + 1 + words < token_count
               && xs_named_by_table(ctx, &tokens[at + 1], words))
            tabled = 1;
         at += 1 + words;
         continue;
      }
      if (at + length >= token_count)
      {
         xs_fail(ctx, "truncated instruction", (unsigned)at);
         break;
      }
      if (opcode == XS_D3D9_DCL && length == 2)
         xs_declare(ctx, tokens[at + 1], tokens[at + 2], &next_register);
      else if (opcode == XS_D3D9_DEF && length == 5)
      {
         if (shader->literal_count >= XENOS_SHADER_MAX_LITERALS)
            xs_fail(ctx, "too many float constants defined",
                  shader->literal_count);
         else
         {
            xenos_shader_literal_t *literal =
               &shader->literals[shader->literal_count++];
            literal->constant_register =
               (unsigned short)(tokens[at + 1] & 0x7FF);
            memcpy(literal->value, &tokens[at + 2], sizeof(literal->value));
            if (literal->constant_register < 256)
               ctx->constants_named[literal->constant_register >> 5]
                  |= (uint32_t)1 << (literal->constant_register & 31);
         }
      }
      else if (opcode == XS_D3D9_DEFI && length == 5)
      {
         unsigned index = tokens[at + 1] & 0x7FF;
         if (index < 16)
         {
            /* A byte each, the step with a sign */
            ctx->int_turns[index]   = tokens[at + 2];
            ctx->ints[index]        = (tokens[at + 2] & 0xFF)
               | ((tokens[at + 3] & 0xFF) << 8)
               | ((tokens[at + 4] & 0xFF) << 16);
            ctx->int_defined[index] = 1;
         }
      }
      else if (opcode != XS_D3D9_DEFI && opcode != XS_D3D9_DEFB)
      {
         /* A register for each depth of comparisons, and of loops that
          * are broken out of */
         if (     opcode == XS_D3D9_IFC || opcode == XS_D3D9_IF
               || opcode == XS_D3D9_REP || opcode == XS_D3D9_LOOP)
         {
            int levels = opcode == XS_D3D9_IFC || (opcode == XS_D3D9_IF
                  ? length && xs_is_predicate(tokens[at + 1])
                  : xs_loop_breaks(tokens, token_count, at + 1 + length));
            if (open < sizeof(kinds))
               kinds[open] = (unsigned char)levels;
            open++;
            if (levels && ++depth > deepest)
               deepest = depth;
            /* An int constant the program does not define is given it */
            if (     (opcode == XS_D3D9_REP || opcode == XS_D3D9_LOOP)
                  && length && (tokens[at + length] & 0x7FF) < 16
                  && !ctx->int_defined[tokens[at + length] & 0x7FF])
               ctx->ints_given |= 1u << (tokens[at + length] & 0x7FF);
         }
         else if ((   opcode == XS_D3D9_ENDIF || opcode == XS_D3D9_ENDREP
                   || opcode == XS_D3D9_ENDLOOP) && open)
         {
            if (--open < sizeof(kinds) && kinds[open] && depth)
               depth--;
         }
         else if (opcode == XS_D3D9_MOVA)
            addresses = 1;
         else if (opcode == XS_D3D9_SETP)
            predicates = 1;
         for (i = 1; i <= length; i++)
         {
            uint32_t parameter = tokens[at + i];
            unsigned type      = ((parameter >> 28) & 7)
               | ((parameter >> 8) & 0x18);
            if (type == XS_D3D9_TEMP && (parameter & 0x7FF) < 32)
               temps |= 1u << (parameter & 0x7FF);
            if (type == XS_D3D9_CONST && (parameter & (1u << 13)))
               relative = 1;
            if (type == XS_D3D9_CONST && (parameter & 0x7FF) < 256)
               ctx->constants_named[(parameter & 0x7FF) >> 5]
                  |= (uint32_t)1 << (parameter & 31);
         }
      }
      at += 1 + length;
   }
   if (deepest > XS_MAX_DEPTH)
      xs_fail(ctx, "branches nested too deep", deepest);
   ctx->pixel_position = XS_NO_REGISTER;
   if (shader->reads_pixel_position)
   {
      /* After the interpolators, where the console compiler has it */
      ctx->pixel_position             = next_register++;
      shader->pixel_position_register = ctx->pixel_position;
   }
   ctx->face          = XS_NO_REGISTER;
   ctx->made_constant = XS_NO_REGISTER;
   if (ctx->wants_face)
      ctx->face = next_register++;
   if (ctx->wants_face || ctx->wants_cube)
   {
      /* What those are worked out with, in the last float constant the
       * program does not read: where the console compiler has its own */
      static const float values[4] = { -1.0f, 2.0f, 1.5f, 0.0f };
      unsigned index = 256;
      if (relative && !tabled)
         xs_fail(ctx, "a cube fetch beside constants addressed relatively"
               " with no table to say which", 0);
      while (index && (ctx->constants_named[(index - 1) >> 5]
               & ((uint32_t)1 << ((index - 1) & 31))))
         index--;
      if (!index || shader->literal_count >= XENOS_SHADER_MAX_LITERALS)
         xs_fail(ctx, "no float constant is left for the tool's own",
               shader->literal_count);
      else
      {
         xenos_shader_literal_t *literal =
            &shader->literals[shader->literal_count++];
         ctx->made_constant         = index - 1;
         literal->constant_register = (unsigned short)(index - 1);
         memcpy(literal->value, values, sizeof(literal->value));
      }
   }
   if (shader->is_vertex && ctx->major < 3)
      xs_implicit_outputs(ctx, tokens, token_count);
   /* The position's fetch first, where the console compiler has it */
   for (i = 1; shader->is_vertex && i < shader->input_count; i++)
      if (     shader->inputs[i].usage == XENOS_SHADER_USAGE_POSITION
            && shader->inputs[i].usage_index == 0)
      {
         xenos_shader_slot_t position = shader->inputs[i];
         memmove(&shader->inputs[1], &shader->inputs[0],
               i * sizeof(shader->inputs[0]));
         shader->inputs[0] = position;
         break;
      }
   /* Interpolators arrive in the registers before these */
   ctx->highest           = next_register ? next_register - 1 : 0;
   for (i = 0; i < 32; i++)
      if (temps & (1u << i))
         ctx->temp_map[i] = (unsigned char)next_register++;
   ctx->address_copy      = XS_NO_REGISTER;
   ctx->address_component = 4;
   if (addresses)
      ctx->address_copy   = next_register++;
   ctx->predicate         = XS_NO_REGISTER;
   if (predicates)
   {
      ctx->predicate      = next_register;
      ctx->predicate_held = next_register + 1;
      next_register      += 3;
   }
   ctx->levels            = next_register;
   next_register         += deepest;
   ctx->scratch           = next_register;
   if (next_register + XS_SCRATCH_COUNT > XS_MAX_REGISTERS)
      xs_fail(ctx, "more registers than a Xenos shader has",
            next_register + XS_SCRATCH_COUNT);
}

static unsigned xs_parameters(const xs_context_t *ctx, const uint32_t *p,
      unsigned length, xs_parameter_t *made)
{
   unsigned used  = 0;
   unsigned count = 0;
   while (used < length && count < XS_MAX_PARAMETERS)
   {
      memset(&made[count], 0, sizeof(made[count]));
      made[count].token = p[used++];
      /* From shader model 2 on, what it is relative to follows */
      if ((made[count].token & (1u << 13)) && ctx->major >= 2
            && used < length)
      {
         made[count].relative     = p[used++];
         made[count].has_relative = 1;
      }
      count++;
   }
   return count;
}

/* The predicate becomes whether level register @index's x is set. */
static void xs_set_predicate(xs_context_t *ctx, unsigned index)
{
   xs_operand_t level = xs_temporary(index);
   xs_target_t nowhere = xs_register_target(index, 0);
   ctx->predicating    = 0;
   xs_scalar(ctx, XS_S_SETP_NE, &nowhere, &level);
   if (!ctx->failed)
      ctx->list[ctx->count - 1].sets_predicate = 1;
   ctx->predicating    = 1;
   /* What a0 was given under another predicate may not have happened */
   ctx->address_component = 4;
}

/* What follows runs where p0's @component is set, or @is_not, and the
 * branches it is in run too; and after it by those alone again */
static void xs_predicate_enter(xs_context_t *ctx, unsigned component,
      int is_not)
{
   xs_target_t gate  = xs_register_target(ctx->predicate_held + 1, 1);
   xs_operand_t open = xs_temporary(ctx->predicate_held + 1);
   xs_operand_t set  = xs_temporary(ctx->predicate);
   xs_operand_t one  = xs_replicated(&set, component);
   ctx->predicating  = 0;
   if (is_not)
      xs_scalar(ctx, XS_S_SEQ, &gate, &one);
   else
      xs_vector(ctx, XS_V_MAX, &gate, &one, &one, NULL);
   if (ctx->depth)
   {
      xs_operand_t runs = xs_temporary(ctx->levels + ctx->depth - 1);
      xs_vector(ctx, XS_V_MUL, &gate, &open, &runs, NULL);
   }
   xs_set_predicate(ctx, ctx->predicate_held + 1);
}

static void xs_predicate_leave(xs_context_t *ctx)
{
   ctx->predicating       = 0;
   ctx->address_component = 4;
   if (ctx->depth)
      xs_set_predicate(ctx, ctx->levels + ctx->depth - 1);
}

/* One in @target where @a compares with @b as a branch's token has it,
 * and zero where not */
static void xs_compare(xs_context_t *ctx, unsigned comparison,
      const xs_target_t *target, const xs_operand_t *a,
      const xs_operand_t *b)
{
   static const unsigned char operation[7] = { 0, XS_V_SGT, XS_V_SEQ,
      XS_V_SGE, XS_V_SGT, XS_V_SNE, XS_V_SGE };
   xs_operand_t left  = xs_replicated(a, 0);
   xs_operand_t right = xs_replicated(b, 0);
   if (comparison < 1 || comparison > 6)
      xs_fail(ctx, "comparison is not translated", comparison);
   /* Less-than and less-or-equal are the others turned round */
   else if (comparison == 4 || comparison == 6)
      xs_vector(ctx, operation[comparison], target, &right, &left, NULL);
   else
      xs_vector(ctx, operation[comparison], target, &left, &right, NULL);
}

/* if, else and endif without a jump: each level of nesting has a
 * register whose x is 1 where its instructions are to run, and every
 * instruction in it is predicated on that. */
static void xs_branch(xs_context_t *ctx, unsigned opcode,
      unsigned comparison, const xs_operand_t *a, const xs_operand_t *b)
{
   xs_target_t level;
   xs_operand_t mine, parent;
   if (opcode == XS_D3D9_IFC)
   {
      if (ctx->depth >= XS_MAX_DEPTH)
      {
         xs_fail(ctx, "branches nested too deep", ctx->depth);
         return;
      }
      level            = xs_register_target(ctx->levels + ctx->depth, 1);
      mine             = xs_temporary(ctx->levels + ctx->depth);
      ctx->predicating = 0;
      xs_compare(ctx, comparison, &level, a, b);
      if (ctx->depth)
      {
         parent = xs_temporary(ctx->levels + ctx->depth - 1);
         xs_vector(ctx, XS_V_MUL, &level, &mine, &parent, NULL);
      }
      xs_set_predicate(ctx, ctx->levels + ctx->depth);
      ctx->depth++;
      return;
   }
   if (!ctx->depth)
   {
      xs_fail(ctx, "else or endif without an if", opcode);
      return;
   }
   if (opcode == XS_D3D9_ELSE)
   {
      level            = xs_register_target(ctx->levels + ctx->depth - 1, 1);
      mine             = xs_temporary(ctx->levels + ctx->depth - 1);
      ctx->predicating = 0;
      if (ctx->depth > 1)
      {
         /* Where the level outside runs and this one did not */
         parent = xs_temporary(ctx->levels + ctx->depth - 2);
         xs_vector(ctx, XS_V_SGT, &level, &parent, &mine, NULL);
      }
      else
         xs_scalar(ctx, XS_S_SEQ, &level, &mine);
      xs_set_predicate(ctx, ctx->levels + ctx->depth - 1);
      return;
   }
   ctx->depth--;
   ctx->predicating       = 0;
   ctx->address_component = 4;
   if (ctx->depth)
      xs_set_predicate(ctx, ctx->levels + ctx->depth - 1);
}

/* if on a bool constant, its else and endif: jumps in the control
 * flow, which the scheduler writes from these markers. */
static void xs_bool_branch(xs_context_t *ctx, unsigned marker,
      uint32_t token)
{
   xs_instruction_t *made;
   unsigned constant = 0;
   int if_not        = 0;
   if (marker == XS_IF_START)
   {
      unsigned modifier = (token >> 24) & 0xF;
      if_not            = modifier == 13;
      if (modifier && !if_not)
      {
         xs_fail(ctx, "source modifier is not translated", modifier);
         return;
      }
   }
   if (marker == XS_IF_START)
   {
      unsigned type  = ((token >> 28) & 7) | ((token >> 8) & 0x18);
      unsigned index = token & 0x7FF;
      if (type != XS_D3D9_CONSTBOOL || index >= 16)
      {
         xs_fail(ctx, "a branch on what is no bool constant", type);
         return;
      }
      /* A pixel shader's bools follow a vertex shader's 128 */
      constant = index + (ctx->shader->is_vertex ? 0 : 128);
      ctx->shader->bools_used |= 1u << (3 - constant / 64);
   }
   made           = xs_append(ctx);
   made->marker   = (unsigned char)marker;
   made->constant = (unsigned char)constant;
   made->if_not   = (unsigned char)if_not;
   ctx->real--;
   ctx->address_component = 4;
}

/* The console's int constant for the program's @index: the same one
 * where the program is given it, and where it defines it one that is
 * given out from the stage's last down, as its compiler does. */
static unsigned xs_loop_constant(xs_context_t *ctx, unsigned index)
{
   xenos_shader_t *shader = ctx->shader;
   unsigned base          = shader->is_vertex ? 0 : 16;
   if (ctx->int_constant[index] == XS_NO_REGISTER)
   {
      unsigned constant = index;
      if (ctx->int_defined[index])
      {
         xenos_shader_loop_t *defined;
         constant = 16;
         while (constant && (   (ctx->ints_given & (1u << (constant - 1)))
                  || (shader->loops_used
                     & ((uint32_t)1 << (base + constant - 1)))))
            constant--;
         if (!constant || shader->loop_count == XENOS_SHADER_MAX_LOOPS)
         {
            xs_fail(ctx, "too many loop counts", shader->loop_count);
            return 0;
         }
         constant--;
         defined                    = &shader->loops[shader->loop_count++];
         defined->constant_register = (unsigned char)(base + constant);
         defined->value             = ctx->ints[index];
      }
      shader->loops_used      |= (uint32_t)1 << (base + constant);
      ctx->int_constant[index] = (unsigned char)(base + constant);
   }
   return ctx->int_constant[index];
}

/* rep and loop, and what closes them: a loop of the console's own, but
 * for a literal count past what one can count, which is written out
 * that many times over.
 *
 * One that is broken out of has a level like a branch's, which starts
 * as the one outside and a break clears: the turn's remaining
 * instructions do nothing, and the console's loop ends where that is
 * what its predicate says. */
static void xs_repeat(xs_context_t *ctx, const uint32_t *tokens,
      size_t token_count, size_t *at, unsigned opcode, uint32_t counter)
{
   xs_instruction_t *made;
   xs_loop_t *loop;
   if (opcode == XS_D3D9_REP || opcode == XS_D3D9_LOOP)
   {
      unsigned type  = ((counter >> 28) & 7) | ((counter >> 8) & 0x18);
      unsigned index = counter & 0x7FF;
      if (type != XS_D3D9_CONSTINT || index >= 16)
      {
         xs_fail(ctx, "a loop's count that is no int constant", index);
         return;
      }
      if (ctx->loop_depth == XS_MAX_LOOPS)
      {
         xs_fail(ctx, "loops nested too deep", ctx->loop_depth);
         return;
      }
      loop              = &ctx->loops[ctx->loop_depth];
      memset(loop, 0, sizeof(*loop));
      loop->start       = *at;
      loop->has_counter = opcode == XS_D3D9_LOOP;
      loop->is_real     = !ctx->int_defined[index]
         || ctx->int_turns[index] <= 255;
      if (loop->is_real)
         loop->constant = (unsigned char)xs_loop_constant(ctx, index);
      else if (loop->has_counter)
      {
         xs_fail(ctx, "a loop of more than 255 turns", ctx->int_turns[index]);
         return;
      }
      else
         loop->left     = ctx->int_turns[index];
      if (xs_loop_breaks(tokens, token_count, *at))
      {
         xs_target_t level;
         xs_operand_t from;
         if (ctx->depth >= XS_MAX_DEPTH)
         {
            xs_fail(ctx, "branches nested too deep", ctx->depth);
            return;
         }
         level            = xs_register_target(ctx->levels + ctx->depth, 1);
         ctx->predicating = 0;
         if (ctx->depth)
         {
            from = xs_temporary(ctx->levels + ctx->depth - 1);
            xs_vector(ctx, XS_V_MAX, &level, &from, &from, NULL);
         }
         else
         {
            /* A one out of whatever is there: whether a constant
             * differs from itself, which is zero or one, and that
             * against itself */
            memset(&from, 0, sizeof(from));
            from.is_constant = 1;
            xs_vector(ctx, XS_V_SNE, &level, &from, &from, NULL);
            from = xs_temporary(ctx->levels);
            xs_vector(ctx, XS_V_SEQ, &level, &from, &from, NULL);
         }
         loop->breaks = 1;
         loop->level  = ctx->depth;
         xs_set_predicate(ctx, ctx->levels + ctx->depth);
         ctx->depth++;
      }
      ctx->loop_depth++;
      if (loop->is_real)
      {
         made           = xs_append(ctx);
         made->marker   = XS_LOOP_START;
         made->constant = loop->constant;
         ctx->real--;
      }
      /* Each turn starts with a0 and the predicate as the last left
       * them */
      ctx->address_component = 4;
      return;
   }
   if (     !ctx->loop_depth
         || ctx->loops[ctx->loop_depth - 1].has_counter
         != (opcode == XS_D3D9_ENDLOOP))
   {
      xs_fail(ctx, "endrep or endloop without what it closes", opcode);
      return;
   }
   loop = &ctx->loops[ctx->loop_depth - 1];
   if (loop->is_real)
   {
      made                   = xs_append(ctx);
      made->marker           = XS_LOOP_END;
      made->constant         = loop->constant;
      made->breaks           = loop->breaks;
      ctx->real--;
      ctx->address_component = 4;
   }
   else if (--loop->left)
   {
      *at = loop->start;
      return;
   }
   ctx->loop_depth--;
   if (loop->breaks)
   {
      ctx->depth--;
      ctx->predicating       = 0;
      ctx->address_component = 4;
      if (ctx->depth)
         xs_set_predicate(ctx, ctx->levels + ctx->depth - 1);
   }
}

/* break, and with @a and @b where they compare as @comparison has it:
 * where it happens every level from the loop's in is cleared. */
static void xs_break(xs_context_t *ctx, unsigned comparison,
      const xs_operand_t *a, const xs_operand_t *b)
{
   unsigned i;
   xs_target_t happens   = xs_register_target(ctx->scratch + 3, 1);
   xs_operand_t happened = xs_temporary(ctx->scratch + 3);
   xs_operand_t runs;
   if (!ctx->loop_depth || !ctx->loops[ctx->loop_depth - 1].breaks
         || !ctx->depth)
   {
      xs_fail(ctx, "a break outside a loop", 0);
      return;
   }
   runs             = xs_temporary(ctx->levels + ctx->depth - 1);
   ctx->predicating = 0;
   if (a)
   {
      xs_compare(ctx, comparison, &happens, a, b);
      xs_vector(ctx, XS_V_MUL, &happens, &happened, &runs, NULL);
   }
   else
      xs_vector(ctx, XS_V_MAX, &happens, &runs, &runs, NULL);
   for (i = ctx->loops[ctx->loop_depth - 1].level; i < ctx->depth; i++)
   {
      xs_target_t level = xs_register_target(ctx->levels + i, 1);
      runs              = xs_temporary(ctx->levels + i);
      xs_vector(ctx, XS_V_SGT, &level, &runs, &happened, NULL);
   }
   xs_set_predicate(ctx, ctx->levels + ctx->depth - 1);
}

/* p0 as @token has it in an if or a break: @a and @b, that compare as
 * what is returned where it is set (or, with a not, where it is not) */
static unsigned xs_predicate_compares(xs_context_t *ctx, uint32_t token,
      xs_operand_t *a, xs_operand_t *b)
{
   int is_not = ((token >> 24) & 0xF) == 13;
   unsigned i;
   if (     ctx->predicate == XS_NO_REGISTER || !xs_is_predicate(token)
         || (((token >> 24) & 0xF) && !is_not))
   {
      xs_fail(ctx, "a predicate that is not p0", token);
      return 1;
   }
   *a = xs_temporary(ctx->predicate);
   for (i = 0; i < 4; i++)
      a->swizzle[i] = (unsigned char)((token >> 16) & 3);
   *b = *a;
   /* One is above minus one, and zero is not above its negative but is
    * no less than it */
   if (is_not)
      a->negate = 1;
   else
      b->negate = 1;
   return is_not ? 3 : 1;
}

/* A predicated instruction has made @target of what p0 is, by @token,
 * in the register for that: into @into, a component where p0's is set. */
static void xs_predicated_merge(xs_context_t *ctx, const xs_target_t *into,
      uint32_t token)
{
   unsigned i;
   int is_not        = ((token >> 24) & 0xF) == 13;
   xs_operand_t made = xs_temporary(ctx->predicate_held);
   xs_operand_t set  = xs_temporary(ctx->predicate);
   for (i = 0; i < 4; i++)
      set.swizzle[i] = (unsigned char)((token >> (16 + 2 * i)) & 3);
   if (!into->is_export)
   {
      xs_operand_t kept = xs_temporary(into->index);
      xs_target_t plain = *into;
      plain.saturate    = 0;
      if (is_not)
         xs_vector(ctx, XS_V_CNDEQ, &plain, &set, &made, &kept);
      else
         xs_vector(ctx, XS_V_CNDEQ, &plain, &set, &kept, &made);
      return;
   }
   /* An output can't be read back: what goes by the same component of p0
    * is written under the console's own predicate */
   for (i = 0; i < 4; i++)
   {
      unsigned j;
      xs_target_t part = *into;
      part.saturate    = 0;
      part.mask        = 0;
      for (j = 0; j < 4; j++)
         if (     (into->mask & (1u << j)) && set.swizzle[j] == i)
            part.mask |= (unsigned char)(1u << j);
      if (!part.mask)
         continue;
      xs_predicate_enter(ctx, i, is_not);
      xs_vector(ctx, XS_V_MAX, &part, &made, &made, NULL);
      xs_predicate_leave(ctx);
   }
}

static void xs_translate(xs_context_t *ctx, const uint32_t *tokens,
      size_t token_count)
{
   size_t at = 1;
   if (ctx->face != XS_NO_REGISTER && !ctx->failed)
   {
      /* The register vPos arrives in has the facing as its first
       * component's sign, of a zero too: so its inverse is taken, then
       * one where that is not below zero, then twice that less one. As
       * the console compiler writes it */
      xs_target_t into   = xs_register_target(ctx->face, 1);
      xs_operand_t given = xs_temporary(ctx->pixel_position);
      xs_operand_t made  = xs_temporary(ctx->face);
      xs_operand_t twice = xs_made_constant(ctx, 1);
      xs_operand_t less  = xs_made_constant(ctx, 0);
      made               = xs_replicated(&made, 0);
      xs_scalar(ctx, XS_S_RCPC, &into, &given);
      xs_scalar(ctx, XS_S_SGE, &into, &made);
      xs_vector(ctx, XS_V_MAD, &into, &made, &twice, &less);
   }
   while (at < token_count && !ctx->failed)
   {
      xs_target_t target, part, result, into;
      xs_operand_t a, b, c, held;
      xs_parameter_t q[XS_MAX_PARAMETERS];
      unsigned parameters;
      uint32_t token   = tokens[at];
      unsigned opcode  = token & 0xFFFF;
      unsigned length  = (token >> 24) & 0xF;
      uint32_t by      = 0;   /* p0, where it is predicated on that */
      if (opcode == XS_D3D9_END)
         break;
      if (opcode == XS_D3D9_COMMENT)
      {
         at += 1 + ((token >> 16) & 0x7FFF);
         continue;
      }
      parameters = xs_parameters(ctx, &tokens[at + 1], length, q);
      at += 1 + length;
      if (     opcode == XS_D3D9_DCL || opcode == XS_D3D9_DEF
            || opcode == XS_D3D9_DEFI || opcode == XS_D3D9_DEFB
            || opcode == XS_D3D9_NOP)
         continue;
      if (token & (1u << 28))
      {
         /* It comes after the destination */
         unsigned i;
         unsigned modifier = parameters > 1 ? (q[1].token >> 24) & 0xF : 0;
         if (     parameters < 2 || !xs_is_predicate(q[1].token)
               || ctx->predicate == XS_NO_REGISTER
               || (modifier && modifier != 13))
         {
            xs_fail(ctx, "a predicate that is not p0", opcode);
            break;
         }
         by = q[1].token;
         parameters--;
         for (i = 1; i < parameters; i++)
            q[i] = q[i + 1];
      }
      /* What has no destination */
      switch (opcode)
      {
         case XS_D3D9_IF:
         case XS_D3D9_IFC:
            if (ctx->branch_depth == sizeof(ctx->branches))
               xs_fail(ctx, "branches nested too deep", ctx->branch_depth);
            else if (parameters != (opcode == XS_D3D9_IF ? 1u : 2u))
               xs_fail(ctx, "truncated instruction", opcode);
            else if (opcode == XS_D3D9_IF)
            {
               int is_bool = !xs_is_predicate(q[0].token);
               ctx->branches[ctx->branch_depth++] = (unsigned char)is_bool;
               if (is_bool)
                  xs_bool_branch(ctx, XS_IF_START, q[0].token);
               else
               {
                  unsigned how = xs_predicate_compares(ctx, q[0].token, &a,
                        &b);
                  xs_branch(ctx, XS_D3D9_IFC, how, &a, &b);
               }
            }
            else
            {
               ctx->branches[ctx->branch_depth++] = 0;
               a = xs_source(ctx, &q[0], 0);
               b = xs_source(ctx, &q[1], 1);
               xs_branch(ctx, opcode, (token >> 16) & 7, &a, &b);
            }
            continue;
         case XS_D3D9_ELSE:
         case XS_D3D9_ENDIF:
            if (!ctx->branch_depth)
               xs_fail(ctx, "else or endif without an if", opcode);
            else if (ctx->branches[ctx->branch_depth - 1])
               xs_bool_branch(ctx, opcode == XS_D3D9_ELSE ? XS_IF_ELSE
                     : XS_IF_END, 0);
            else
               xs_branch(ctx, opcode, 0, NULL, NULL);
            if (opcode == XS_D3D9_ENDIF && ctx->branch_depth)
               ctx->branch_depth--;
            continue;
         case XS_D3D9_TEXKILL:
            if (parameters != 1 || ctx->shader->is_vertex)
               xs_fail(ctx, "a pixel kill out of place", opcode);
            else
            {
               /* Discarded where a component its mask names is below
                * zero: where its negative is the greater. The others
                * are one of those over again */
               xs_parameter_t of = q[0];
               unsigned mask     = (of.token >> 16) & 0xF;
               unsigned first    = 0;
               unsigned i;
               of.token          = (of.token & 0xF000FFFFu) | (0xE4u << 16);
               a                 = xs_source(ctx, &of, 0);
               while (first < 3 && !(mask & (1u << first)))
                  first++;
               for (i = 0; i < 4; i++)
                  if (!(mask & (1u << i)))
                     a.swizzle[i] = a.swizzle[first];
               /* Predicated, once for each component of p0 it goes by */
               for (i = 0; i < 4 && !(!by && i); i++)
               {
                  xs_operand_t less;
                  unsigned j, taken = 4;
                  b = a;
                  if (by)
                  {
                     for (j = 0; j < 4; j++)
                        if (     (mask & (1u << j))
                              && ((by >> (16 + 2 * j)) & 3) == i)
                           taken = j;
                     if (taken == 4)
                        continue;
                     for (j = 0; j < 4; j++)
                        if (     !(mask & (1u << j))
                              || ((by >> (16 + 2 * j)) & 3) != i)
                           b.swizzle[j] = a.swizzle[taken];
                     xs_predicate_enter(ctx, i, ((by >> 24) & 0xF) == 13);
                  }
                  less         = b;
                  less.negate ^= 1;
                  /* No register is written: the console compiler names
                   * the first, and so no more are counted for it */
                  target       = xs_register_target(0, 0);
                  xs_vector(ctx, XS_V_KILL_GT, &target, &less, &b, NULL);
                  if (!ctx->failed)
                     ctx->list[ctx->count - 1].barrier = 1;
                  if (by)
                     xs_predicate_leave(ctx);
               }
               ctx->shader->kills = 1;
            }
            continue;
         case XS_D3D9_REP:
         case XS_D3D9_LOOP:
         case XS_D3D9_ENDREP:
         case XS_D3D9_ENDLOOP:
            if ((opcode == XS_D3D9_REP && parameters != 1)
                  || (opcode == XS_D3D9_LOOP && parameters != 2))
               xs_fail(ctx, "truncated instruction", opcode);
            else
               xs_repeat(ctx, tokens, token_count, &at, opcode,
                     parameters ? q[parameters - 1].token : 0);
            continue;
         case XS_D3D9_BREAK:
            xs_break(ctx, 0, NULL, NULL);
            continue;
         case XS_D3D9_BREAKP:
            if (parameters != 1)
               xs_fail(ctx, "truncated instruction", opcode);
            else
            {
               unsigned how = xs_predicate_compares(ctx, q[0].token, &a, &b);
               xs_break(ctx, how, &a, &b);
            }
            continue;
         case XS_D3D9_SETP:
         {
            static const unsigned char operation[7] = { 0, XS_V_SGT,
               XS_V_SEQ, XS_V_SGE, XS_V_SGT, XS_V_SNE, XS_V_SGE };
            unsigned how = (token >> 16) & 7;
            if (parameters != 3 || by || !xs_is_predicate(q[0].token))
               xs_fail(ctx, "truncated instruction", opcode);
            else if (how < 1 || how > 6)
               xs_fail(ctx, "comparison is not translated", how);
            else
            {
               a      = xs_source(ctx, &q[1], 0);
               b      = xs_source(ctx, &q[2], 1);
               target = xs_register_target(ctx->predicate,
                     (q[0].token >> 16) & 0xF);
               /* Less-than and less-or-equal turned round */
               if (how == 4 || how == 6)
                  xs_vector(ctx, operation[how], &target, &b, &a, NULL);
               else
                  xs_vector(ctx, operation[how], &target, &a, &b, NULL);
            }
            continue;
         }
         case XS_D3D9_BREAKC:
            if (parameters != 2)
            {
               xs_fail(ctx, "truncated instruction", opcode);
               continue;
            }
            a = xs_source(ctx, &q[0], 0);
            b = xs_source(ctx, &q[1], 1);
            xs_break(ctx, (token >> 16) & 7, &a, &b);
            continue;
         case XS_D3D9_MOVA:
            if (parameters != 2 || ctx->address_copy == XS_NO_REGISTER)
               xs_fail(ctx, "truncated instruction", opcode);
            else
            {
               /* Kept whole: a0 is given the component a constant is
                * read by when it is read */
               a      = xs_source(ctx, &q[1], 0);
               target = xs_register_target(ctx->address_copy,
                     (q[0].token >> 16) & 0xF);
               part   = target;
               if (by)
                  part.index = (unsigned char)ctx->predicate_held;
               xs_vector(ctx, XS_V_MAX, &part, &a, &a, NULL);
               if (by)
                  xs_predicated_merge(ctx, &target, by);
               ctx->address_component = 4;
            }
            continue;
         case XS_D3D9_MOV: case XS_D3D9_ADD: case XS_D3D9_SUB:
         case XS_D3D9_MAD: case XS_D3D9_MUL: case XS_D3D9_RCP:
         case XS_D3D9_RSQ: case XS_D3D9_DP3: case XS_D3D9_DP4:
         case XS_D3D9_MIN: case XS_D3D9_MAX: case XS_D3D9_SLT:
         case XS_D3D9_SGE: case XS_D3D9_EXP: case XS_D3D9_LOG:
         case XS_D3D9_LRP: case XS_D3D9_FRC: case XS_D3D9_POW:
         case XS_D3D9_ABS: case XS_D3D9_NRM: case XS_D3D9_SINCOS:
         case XS_D3D9_TEX: case XS_D3D9_CMP: case XS_D3D9_DP2ADD:
         case XS_D3D9_TEXLDL: case XS_D3D9_TEXLDD:
         case XS_D3D9_DSX: case XS_D3D9_DSY:
            break;
         default:
            xs_fail(ctx, "instruction is not translated", opcode);
      }
      if (!ctx->failed && parameters < (unsigned)(
                 opcode == XS_D3D9_MAD || opcode == XS_D3D9_CMP
              || opcode == XS_D3D9_DP2ADD || opcode == XS_D3D9_LRP ? 4
            : opcode == XS_D3D9_MOV || opcode == XS_D3D9_ABS
              || opcode == XS_D3D9_FRC || opcode == XS_D3D9_RCP
              || opcode == XS_D3D9_RSQ || opcode == XS_D3D9_EXP
              || opcode == XS_D3D9_LOG || opcode == XS_D3D9_NRM
              || opcode == XS_D3D9_SINCOS || opcode == XS_D3D9_DSX
              || opcode == XS_D3D9_DSY ? 2 : 3))
         xs_fail(ctx, "truncated instruction", opcode);
      if (ctx->failed)
         break;
      target = xs_destination(ctx, q[0].token);
      into   = target;
      if (by)
      {
         target.is_export = 0;
         target.index     = (unsigned char)ctx->predicate_held;
      }
      held   = xs_temporary(ctx->scratch + 3);
      result = xs_register_target(ctx->scratch + 3, 0xF);
      switch (opcode)
      {
         case XS_D3D9_MOV:
            a = xs_source(ctx, &q[1], 0);
            if (xs_uniform(&a, target.mask, &b))
               xs_scalar(ctx, XS_S_MAX, &target, &b);
            else
               xs_vector(ctx, XS_V_MAX, &target, &a, &a, NULL);
            break;
         case XS_D3D9_ABS:
            a = xs_source(ctx, &q[1], 0);
            b = a;
            b.negate ^= 1;
            xs_vector(ctx, XS_V_MAX, &target, &a, &b, NULL);
            break;
         case XS_D3D9_FRC:
            a = xs_source(ctx, &q[1], 0);
            if (xs_uniform(&a, target.mask, &b))
               xs_scalar(ctx, XS_S_FRC, &target, &b);
            else
               xs_vector(ctx, XS_V_FRC, &target, &a, &a, NULL);
            break;
         case XS_D3D9_ADD:
         case XS_D3D9_SUB:
         case XS_D3D9_MUL:
         case XS_D3D9_MIN:
         case XS_D3D9_MAX:
         case XS_D3D9_SGE:
         case XS_D3D9_SLT:
         case XS_D3D9_DP3:
         case XS_D3D9_DP4:
            a = xs_source(ctx, &q[1], 0);
            b = xs_source(ctx, &q[2], 1);
            if (opcode == XS_D3D9_SUB)
               b.negate ^= 1;
            if (opcode == XS_D3D9_SLT)
               xs_vector(ctx, XS_V_SGT, &target, &b, &a, NULL);
            else
               xs_vector(ctx,
                       opcode == XS_D3D9_MUL ? XS_V_MUL
                     : opcode == XS_D3D9_MIN ? XS_V_MIN
                     : opcode == XS_D3D9_MAX ? XS_V_MAX
                     : opcode == XS_D3D9_SGE ? XS_V_SGE
                     : opcode == XS_D3D9_DP3 ? XS_V_DP3
                     : opcode == XS_D3D9_DP4 ? XS_V_DP4 : XS_V_ADD,
                     &target, &a, &b, NULL);
            break;
         case XS_D3D9_MAD:
         case XS_D3D9_CMP:
         case XS_D3D9_DP2ADD:
            a = xs_source(ctx, &q[1], 0);
            b = xs_source(ctx, &q[2], 1);
            c = xs_source(ctx, &q[3], 2);
            xs_vector(ctx,
                    opcode == XS_D3D9_MAD ? XS_V_MAD
                  : opcode == XS_D3D9_CMP ? XS_V_CNDGE : XS_V_DP2ADD,
                  &target, &a, &b, &c);
            break;
         case XS_D3D9_LRP:
            /* s0 * (s1 - s2) + s2 */
            a = xs_source(ctx, &q[1], 0);
            b = xs_source(ctx, &q[2], 1);
            c = xs_source(ctx, &q[3], 2);
            c.negate ^= 1;
            xs_vector(ctx, XS_V_ADD, &result, &b, &c, NULL);
            c.negate ^= 1;
            xs_vector(ctx, XS_V_MAD, &target, &a, &held, &c);
            break;
         case XS_D3D9_RCP:
         case XS_D3D9_RSQ:
         case XS_D3D9_EXP:
         case XS_D3D9_LOG:
            a = xs_source(ctx, &q[1], 0);
            if (opcode == XS_D3D9_RSQ || opcode == XS_D3D9_LOG)
            {
               /* Of the absolute value, which a constant has no bit for */
               if (a.is_constant)
               {
                  b = xs_replicated(&a, 0);
                  b.negate = 0;
                  part = xs_register_target(ctx->scratch, 0xF);
                  xs_vector(ctx, XS_V_MAX, &part, &b, &b, NULL);
                  a = xs_temporary(ctx->scratch);
               }
               a.absolute = 1;
               a.negate   = 0;
            }
            xs_scalar(ctx,
                    opcode == XS_D3D9_RCP ? XS_S_RCP
                  : opcode == XS_D3D9_RSQ ? XS_S_RSQ
                  : opcode == XS_D3D9_EXP ? XS_S_EXP : XS_S_LOG,
                  &target, &a);
            break;
         case XS_D3D9_SINCOS:
            a = xs_source(ctx, &q[1], 0);
            {
               /* The cosine into x and the sine into y. The source may
                * be one of those two: that one is written last */
               int sine_first = !(   !target.is_export && !a.is_constant
                     && a.index == target.index && a.swizzle[0] == 1);
               unsigned turn;
               for (turn = 0; turn < 2; turn++)
               {
                  int sine  = sine_first ? turn == 0 : turn == 1;
                  part      = target;
                  part.mask = (unsigned char)(target.mask & (sine ? 2 : 1));
                  if (part.mask)
                     xs_scalar(ctx, sine ? XS_S_SIN : XS_S_COS, &part, &a);
               }
            }
            break;
         case XS_D3D9_POW:
            /* 2 ^ (log2(|s0|) * s1) */
            a          = xs_source(ctx, &q[1], 0);
            b          = xs_source(ctx, &q[2], 1);
            b          = xs_replicated(&b, 0);
            if (a.is_constant)
            {
               c = xs_replicated(&a, 0);
               c.negate = 0;
               part = xs_register_target(ctx->scratch, 0xF);
               xs_vector(ctx, XS_V_MAX, &part, &c, &c, NULL);
               a = xs_temporary(ctx->scratch);
            }
            a.absolute = 1;
            a.negate   = 0;
            xs_scalar(ctx, XS_S_LOG, &result, &a);
            xs_vector(ctx, XS_V_MUL, &result, &held, &b, NULL);
            xs_scalar(ctx, XS_S_EXP, &target, &held);
            break;
         case XS_D3D9_NRM:
            a = xs_source(ctx, &q[1], 0);
            xs_vector(ctx, XS_V_DP3, &result, &a, &a, NULL);
            xs_scalar(ctx, XS_S_RSQ, &result, &held);
            xs_vector(ctx, XS_V_MUL, &target, &a, &held, NULL);
            break;
         case XS_D3D9_DSX:
         case XS_D3D9_DSY:
            if (ctx->shader->is_vertex)
            {
               xs_fail(ctx, "a derivative in a vertex shader", opcode);
               break;
            }
            a = xs_source(ctx, &q[1], 0);
            xs_gradients(ctx, &target, &a, opcode == XS_D3D9_DSY);
            break;
         case XS_D3D9_TEXLDD:
            if (parameters != 5)
            {
               xs_fail(ctx, "truncated instruction", opcode);
               break;
            }
            a = xs_source(ctx, &q[1], 0);
            xs_texture_fetch(ctx, &target, &a, q[2].token & 0x7FF,
                  XS_TEXTURE_GRADIENTS, &q[3]);
            break;
         case XS_D3D9_TEX:
         case XS_D3D9_TEXLDL:
            /* texld, and with its controls texldp and texldb */
            if (parameters != 3 || ((token >> 16) & 0xFF) > 2
                  || (opcode == XS_D3D9_TEXLDL && ((token >> 16) & 0xFF)))
            {
               xs_fail(ctx, "a texture fetch of a kind not translated",
                     (token >> 16) & 0xFF);
               break;
            }
            a = xs_source(ctx, &q[1], 0);
            xs_texture_fetch(ctx, &target, &a, q[2].token & 0x7FF,
                  opcode == XS_D3D9_TEXLDL ? XS_TEXTURE_LOD
                  : (token >> 16) & 0xFF, NULL);
            break;
         default:
            xs_fail(ctx, "instruction is not translated", opcode);
      }
      if (by)
         xs_predicated_merge(ctx, &into, by);
   }
   if (!ctx->failed && (ctx->depth || ctx->loop_depth || ctx->branch_depth))
      xs_fail(ctx, "a branch or loop is left open", ctx->depth);
}

/* Half of a pair of control flow instructions, 48 bits each */
static void xs_control(uint32_t *code, unsigned index, uint32_t low,
      unsigned high)
{
   uint32_t *pair = code + (index / 2) * 3;
   if (index & 1)
   {
      pair[1] |= low << 16;
      pair[2]  = (low >> 16) | ((uint32_t)high << 16);
   }
   else
   {
      pair[0] = low;
      pair[1] = high;
   }
}

/* What an instruction reads and writes, for telling whether two of
 * them can change places or become one: registers with the components
 * of each. An exported register counts as one past the temporaries. */
#define XS_SET_EXPORT 64

static int xs_three_operands(unsigned vector)
{
   return vector == XS_V_MAD || vector == XS_V_CNDGE
      || vector == XS_V_DP2ADD || vector == 12 || vector == 14;
}

/* A vector operation that makes each component of its own operands'
 * components alone: add to cndgt, in the order of their numbers */
static int xs_componentwise(unsigned vector)
{
   return vector <= 14;
}

/* A vector operation that does something besides what it writes: sets
 * the predicate, kills or gives a0 */
static int xs_vector_acts(unsigned vector)
{
   return vector >= 20 && vector != 28;
}

/* A scalar operation of a constant and a register: the register's number
 * is where its operand has no use for it, in the operation's lowest bit,
 * the bit for a register and the middle of the swizzle */
static int xs_scalar_mixed(const xs_instruction_t *instruction)
{
   unsigned scalar = instruction->words[0] >> 26;
   return !instruction->is_fetch && !instruction->marker
      && scalar >= XS_S_MULC && scalar <= XS_S_SUBC + 1;
}

static unsigned xs_mixed_register(const uint32_t *w)
{
   return ((w[0] >> 26) & 1) | ((w[2] >> 28) & 2) | (w[1] & 0x3C);
}

static void xs_set_mixed_register(uint32_t *w, unsigned index)
{
   w[0] = (w[0] & ~((uint32_t)1 << 26)) | ((uint32_t)(index & 1) << 26);
   w[1] = (w[1] & ~(uint32_t)0x3C) | (index & 0x3C);
   w[2] = (w[2] & ~((uint32_t)1 << 29)) | ((uint32_t)(index & 2) << 28);
}

/* The places of the swizzle of operand @which that the instruction goes
 * by, a bit each */
static unsigned xs_places(const xs_instruction_t *instruction,
      unsigned which)
{
   const uint32_t *w = instruction->words;
   unsigned places   = 0;
   unsigned vector   = (w[2] >> 24) & 31;
   unsigned written  = (w[0] >> 16) & 15;
   int three         = xs_three_operands(vector);
   if ((which < 2 || three) && (written || xs_vector_acts(vector)))
   {
      if (xs_componentwise(vector))
         places = written;
      else if (vector == XS_V_DP3)
         places = 7;
      else if (vector == XS_V_DP2ADD)
         places = which == 2 ? 1 : 3;
      else
         places = 15;
   }
   /* A scalar operation's two: the fourth place and the first */
   if (which == 2 && (w[0] >> 26) != XS_S_RETAIN_PREV && !three)
      places |= 9;
   return places;
}

static unsigned xs_reads(const xs_instruction_t *instruction,
      unsigned char *registers, unsigned char *masks)
{
   const uint32_t *w = instruction->words;
   unsigned i, j;
   unsigned count    = 0;
   if (instruction->marker)
      return 0;
   if (instruction->is_fetch)
   {
      registers[0] = (unsigned char)((w[0] >> 5) & 63);
      masks[0]     = (unsigned char)(1u << ((w[0] >> 26) & 3));
      /* A vertex's index is one component; coordinates are three */
      if (!instruction->is_vertex_fetch)
         masks[0] |= (unsigned char)((1u << ((w[0] >> 28) & 3))
               | (1u << (w[0] >> 30)));
      return 1;
   }
   for (i = 0; i < 3; i++)
   {
      uint32_t swizzle = (w[1] >> (16 - 8 * i)) & 0xFF;
      unsigned places  = xs_places(instruction, i);
      unsigned mask    = 0;
      if (i == 2 && xs_scalar_mixed(instruction))
      {
         registers[count] = (unsigned char)xs_mixed_register(w);
         masks[count++]   = (unsigned char)(1u << (swizzle & 3));
         continue;
      }
      if (!((w[2] >> (31 - i)) & 1))
         continue;
      for (j = 0; j < 4; j++)
         if (places & (1u << j))
            mask |= 1u << ((((swizzle >> (2 * j)) & 3) + j) & 3);
      if (!mask)
         continue;
      registers[count] = (unsigned char)((w[2] >> (16 - 8 * i)) & 63);
      masks[count++]   = (unsigned char)mask;
   }
   return count;
}

static unsigned xs_writes(const xs_instruction_t *instruction,
      unsigned char *registers, unsigned char *masks)
{
   const uint32_t *w = instruction->words;
   unsigned count    = 0;
   unsigned vector   = (w[0] >> 16) & 15;
   unsigned scalar   = (w[0] >> 20) & 15;
   if (instruction->marker)
      return 0;
   if (instruction->is_fetch)
   {
      /* A level or a gradient goes to the texture unit alone */
      if ((w[1] & 0xFFF) == 0xFFF)
         return 0;
      registers[0] = (unsigned char)((w[0] >> 12) & 63);
      masks[0]     = 0xF;
      return 1;
   }
   if ((w[0] >> 15) & 1)
   {
      registers[0] = (unsigned char)(XS_SET_EXPORT + (w[0] & 63));
      masks[0]     = (unsigned char)(vector | scalar);
      return 1;
   }
   if (vector)
   {
      registers[count] = (unsigned char)(w[0] & 63);
      masks[count++]   = (unsigned char)vector;
   }
   if (scalar)
   {
      registers[count] = (unsigned char)((w[0] >> 8) & 63);
      masks[count++]   = (unsigned char)scalar;
   }
   return count;
}

static int xs_overlap(const unsigned char *registers_a,
      const unsigned char *masks_a, unsigned count_a,
      const unsigned char *registers_b, const unsigned char *masks_b,
      unsigned count_b)
{
   unsigned i, j;
   for (i = 0; i < count_a; i++)
      for (j = 0; j < count_b; j++)
         if (registers_a[i] == registers_b[j] && (masks_a[i] & masks_b[j]))
            return 1;
   return 0;
}

/* Whether @first writes anything @second reads */
static int xs_feeds(const xs_instruction_t *first,
      const xs_instruction_t *second)
{
   unsigned char wr[2], wm[2], rr[3], rm[3];
   unsigned writes = xs_writes(first, wr, wm);
   unsigned reads  = xs_reads(second, rr, rm);
   return xs_overlap(wr, wm, writes, rr, rm, reads);
}

static int xs_same_target(const xs_instruction_t *a,
      const xs_instruction_t *b)
{
   unsigned char ar[2], am[2], br[2], bm[2];
   unsigned writes_a = xs_writes(a, ar, am);
   unsigned writes_b = xs_writes(b, br, bm);
   return xs_overlap(ar, am, writes_a, br, bm, writes_b);
}

/* Arithmetic that can be moved past its neighbours or share an
 * instruction: not a fetch, an end of a loop, what sets the predicate
 * or a0, or what reads a constant by a0 or by its absolute value. */
static int xs_movable(const xs_instruction_t *instruction)
{
   const uint32_t *w = instruction->words;
   return !instruction->marker && !instruction->is_fetch
      && !instruction->sets_predicate && !instruction->barrier
      && ((w[2] >> 24) & 31) != XS_V_MAXA
      && !((w[1] >> 29) & 7) && !((w[0] >> 7) & 1);
}

static int xs_scalar_only(const xs_instruction_t *instruction)
{
   const uint32_t *w = instruction->words;
   return xs_movable(instruction) && !((w[0] >> 16) & 15)
      && (w[0] >> 26) != XS_S_RETAIN_PREV;
}

/* A vector operation of two operands with its scalar half idle */
static int xs_vector_only(const xs_instruction_t *instruction)
{
   const uint32_t *w = instruction->words;
   return xs_movable(instruction) && ((w[0] >> 16) & 15)
      && !((w[0] >> 20) & 15) && (w[0] >> 26) == XS_S_RETAIN_PREV
      && !xs_three_operands((w[2] >> 24) & 31);
}

/* Takes out what a pass is done with: an instruction no other is like */
#define XS_GONE(instruction) ((instruction)->words[0] == 0xFFFFFFFFu \
      && !(instruction)->marker)

static void xs_close_up(xs_context_t *ctx)
{
   unsigned i;
   unsigned kept = 0;
   for (i = 0; i < ctx->count; i++)
   {
      if (XS_GONE(&ctx->list[i]))
      {
         /* An alloc it asked for is still made where it stood */
         if (ctx->list[i].alloc && i + 1 < ctx->count)
            ctx->list[i + 1].alloc |= ctx->list[i].alloc;
         ctx->real--;
         continue;
      }
      ctx->list[kept++] = ctx->list[i];
   }
   ctx->count = kept;
}

/* Where a component of a register came from, while it is still there */
typedef struct xs_copy
{
   unsigned char known;
   unsigned char is_constant;
   unsigned char index;
   unsigned char component;
   unsigned char negate;
   unsigned char predicated;
} xs_copy_t;

static void xs_copies_forget(xs_copy_t (*copies)[4], unsigned index,
      unsigned mask)
{
   unsigned i, j;
   for (j = 0; j < 4; j++)
      if (mask & (1u << j))
         copies[index][j].known = 0;
   for (i = 0; i < XS_MAX_REGISTERS; i++)
      for (j = 0; j < 4; j++)
         if (     copies[i][j].known && !copies[i][j].is_constant
               && copies[i][j].index == index
               && (mask & (1u << copies[i][j].component)))
            copies[i][j].known = 0;
}

/* Operand @which of the instruction from where what it reads came from,
 * if all of it is from the one register or constant */
static void xs_copy_into(xs_instruction_t *instruction, unsigned which,
      xs_copy_t (*copies)[4])
{
   uint32_t *w       = instruction->words;
   unsigned shift    = 16 - 8 * which;
   unsigned index    = (w[2] >> shift) & 0xFF;
   uint32_t swizzle  = (w[1] >> shift) & 0xFF;
   uint32_t made     = 0;
   unsigned places   = xs_places(instruction, which);
   const xs_copy_t *first = NULL;
   unsigned j;
   if (!((w[2] >> (31 - which)) & 1) || !places)
      return;
   for (j = 0; j < 4; j++)
   {
      const xs_copy_t *from;
      if (!(places & (1u << j)))
         continue;
      from = &copies[index & 63][(((swizzle >> (2 * j)) & 3) + j) & 3];
      if (!from->known || (from->predicated && !instruction->predicated))
         return;
      if (first && (from->is_constant != first->is_constant
               || from->index != first->index
               || from->negate != first->negate))
         return;
      if (!first)
         first = from;
      made |= (uint32_t)((from->component - j) & 3) << (2 * j);
   }
   /* One bit has every constant of an instruction read by its absolute
    * value, and another by a0 or aL */
   if (first->is_constant && ((index & 0x80) || ((w[0] >> 7) & 1)
            || (w[1] >> 29)))
      return;
   if (first->negate && !(index & 0x80))
      w[1] ^= (uint32_t)1 << (26 - which);
   w[1] = (w[1] & ~((uint32_t)0xFF << shift)) | (made << shift);
   w[2] = (w[2] & ~((uint32_t)0xFF << shift))
      | ((uint32_t)(first->index | (index & 0x80)) << shift);
   if (first->is_constant)
      w[2] &= ~((uint32_t)1 << (31 - which));
}

/* A copy's readers take what was copied from where it came: Direct3D 9
 * lets an instruction read one constant and few of its inputs, so its
 * programs are full of them. Between two places the control flow goes
 * to or from alone. */
static void xs_forward(xs_context_t *ctx)
{
   static const xs_copy_t nothing = { 0, 0, 0, 0, 0, 0 };
   xs_copy_t copies[XS_MAX_REGISTERS][4];
   unsigned i, j, k;
   for (i = 0; i < XS_MAX_REGISTERS; i++)
      for (j = 0; j < 4; j++)
         copies[i][j] = nothing;
   for (i = 0; i < ctx->count; i++)
   {
      xs_instruction_t *instruction = &ctx->list[i];
      uint32_t *w                   = instruction->words;
      unsigned char registers[2], masks[2];
      unsigned count, vector, scalar, written;
      int whole;
      if (instruction->marker)
      {
         for (j = 0; j < XS_MAX_REGISTERS; j++)
            for (k = 0; k < 4; k++)
               copies[j][k].known = 0;
         continue;
      }
      if (instruction->is_fetch && !instruction->is_vertex_fetch)
      {
         /* A register's three components, as they are */
         unsigned index         = (w[0] >> 5) & 63;
         const xs_copy_t *first = &copies[index][(w[0] >> 26) & 3];
         uint32_t made          = 0;
         for (j = 0; j < 3; j++)
         {
            const xs_copy_t *from =
               &copies[index][(w[0] >> (26 + 2 * j)) & 3];
            if (     !from->known || from->is_constant || from->negate
                  || from->index != first->index
                  || (from->predicated && !instruction->predicated))
               break;
            made |= (uint32_t)from->component << (26 + 2 * j);
         }
         if (j == 3)
            w[0] = (w[0] & 0x03FFF81Fu) | made
               | ((uint32_t)first->index << 5);
      }
      else if (!instruction->is_fetch)
         for (j = 0; j < 3; j++)
            xs_copy_into(instruction, j, copies);
      if (instruction->sets_predicate)
         for (j = 0; j < XS_MAX_REGISTERS; j++)
            for (k = 0; k < 4; k++)
               if (copies[j][k].predicated)
                  copies[j][k].known = 0;
      count = xs_writes(instruction, registers, masks);
      for (j = 0; j < count; j++)
         if (registers[j] < XS_SET_EXPORT)
            xs_copies_forget(copies, registers[j], masks[j]);
      /* A copy itself: the greater of a thing and itself, into a
       * register that is not where it is from */
      vector  = (w[2] >> 24) & 31;
      scalar  = w[0] >> 26;
      written = (w[0] >> 16) & 15;
      whole   = written && scalar == XS_S_RETAIN_PREV;
      if (     instruction->is_fetch || instruction->barrier
            || ((w[0] >> 15) & 1) || ((w[0] >> 24) & 3) || (w[1] >> 29)
            || ((w[0] >> 7) & 1) || vector != XS_V_MAX
            || !(whole || (!written && scalar == XS_S_MAX)))
         continue;
      {
         unsigned which   = whole ? 0 : 2;
         unsigned shift   = 16 - 8 * which;
         uint32_t swizzle = (w[1] >> shift) & 0xFF;
         unsigned index   = (w[2] >> shift) & 0xFF;
         int constant     = !((w[2] >> (31 - which)) & 1);
         unsigned to      = whole ? w[0] & 63 : (w[0] >> 8) & 63;
         if (!whole)
            written       = (w[0] >> 20) & 15;
         if (!constant && ((index & 0x80) || index == to))
            continue;
         if (whole && (((w[2] >> 16) ^ (w[2] >> 8)) & 0xFF))
            continue;
         if (whole && ((((w[2] >> 31) ^ (w[2] >> 30)) & 1)
                  || (((w[1] >> 26) ^ (w[1] >> 25)) & 1)))
            continue;
         for (j = 0; j < 4; j++)
         {
            unsigned place   = whole ? j : 3;
            unsigned from    = (((swizzle >> (2 * place)) & 3) + place) & 3;
            unsigned other   = whole
               ? (((w[1] >> (8 + 2 * j)) & 3) + j) & 3 : swizzle & 3;
            if (!(written & (1u << j)) || from != other)
               continue;
            copies[to][j].known       = 1;
            copies[to][j].is_constant = (unsigned char)constant;
            copies[to][j].index       = (unsigned char)index;
            copies[to][j].component   = (unsigned char)from;
            copies[to][j].negate      =
               (unsigned char)((w[1] >> (26 - which)) & 1);
            copies[to][j].predicated  = instruction->predicated;
         }
      }
   }
}

/* The components of the registers that something will still read, four
 * bits a register */
typedef struct xs_live
{
   uint32_t bits[XS_MAX_REGISTERS / 8];
} xs_live_t;

static unsigned xs_live_mask(const xs_live_t *live, unsigned index)
{
   return (live->bits[index >> 3] >> (4 * (index & 7))) & 15;
}

static void xs_live_join(xs_live_t *live, const xs_live_t *other)
{
   unsigned i;
   for (i = 0; i < XS_MAX_REGISTERS / 8; i++)
      live->bits[i] |= other->bits[i];
}

/* What is live before an instruction, from what is after it */
static void xs_live_before(const xs_instruction_t *instruction,
      xs_live_t *live)
{
   unsigned char registers[3], masks[3];
   unsigned i;
   unsigned count = xs_writes(instruction, registers, masks);
   /* One that may not run leaves what was there */
   for (i = 0; i < count && !instruction->predicated; i++)
      if (registers[i] < XS_SET_EXPORT)
         live->bits[registers[i] >> 3] &=
            ~((uint32_t)masks[i] << (4 * (registers[i] & 7)));
   count = xs_reads(instruction, registers, masks);
   for (i = 0; i < count; i++)
      live->bits[registers[i] >> 3] |=
         (uint32_t)masks[i] << (4 * (registers[i] & 7));
}

/* @after gets what is live after each instruction and marker; the return
 * value is what is before the first. NULL if there is no memory. A loop's
 * end goes on to what follows and to its first turn again, which is
 * found out by going over it all until nothing is added. */
static xs_live_t *xs_liveness(xs_context_t *ctx, xs_live_t *entry)
{
   xs_live_t *after = (xs_live_t*)calloc(ctx->count + 1, sizeof(*after));
   /* What is live at the first of each loop's turns, by its start */
   xs_live_t *heads = (xs_live_t*)calloc(ctx->count + 1, sizeof(*heads));
   int changed      = 1;
   if (!after || !heads)
   {
      free(after);
      free(heads);
      xs_fail(ctx, "out of memory", ctx->count);
      return NULL;
   }
   while (changed)
   {
      xs_live_t live;
      xs_live_t ends[XS_MAX_LOOPS + 32], elses[XS_MAX_LOOPS + 32];
      unsigned starts[XS_MAX_LOOPS + 32];
      unsigned open = 0;
      unsigned i    = ctx->count;
      changed       = 0;
      memset(&live, 0, sizeof(live));
      while (i--)
      {
         const xs_instruction_t *instruction = &ctx->list[i];
         if (     instruction->marker == XS_LOOP_END
               || instruction->marker == XS_IF_END)
         {
            unsigned nested = 1;
            unsigned start  = i;
            while (nested)
            {
               unsigned marker = ctx->list[--start].marker;
               if (marker == XS_LOOP_END || marker == XS_IF_END)
                  nested++;
               else if (marker == XS_LOOP_START || marker == XS_IF_START)
                  nested--;
            }
            ends[open]     = live;
            elses[open]    = live;
            starts[open++] = start;
            if (instruction->marker == XS_LOOP_END)
               xs_live_join(&live, &heads[start]);
            after[i]       = live;
            continue;
         }
         after[i] = live;
         if (instruction->marker == XS_IF_ELSE)
         {
            /* The end of the one side goes past the other */
            elses[open - 1] = live;
            live            = ends[open - 1];
         }
         else if (instruction->marker == XS_IF_START)
            xs_live_join(&live, &elses[--open]);
         else if (instruction->marker == XS_LOOP_START)
         {
            open--;
            if (memcmp(&heads[starts[open]], &live, sizeof(live)))
            {
               xs_live_join(&heads[starts[open]], &live);
               changed = 1;
            }
            /* And past it, where it has no turns */
            xs_live_join(&live, &ends[open]);
         }
         else
            xs_live_before(instruction, &live);
      }
      *entry = live;
   }
   free(heads);
   return after;
}

/* What nothing reads is not written, and what writes nothing goes */
static void xs_trim(xs_context_t *ctx)
{
   int changed = 1;
   while (changed && !ctx->failed)
   {
      unsigned i;
      xs_live_t entry;
      xs_live_t *after = xs_liveness(ctx, &entry);
      changed          = 0;
      if (!after)
         return;
      for (i = 0; i < ctx->count; i++)
      {
         xs_instruction_t *instruction = &ctx->list[i];
         uint32_t *w                   = instruction->words;
         unsigned vector, scalar;
         if (     instruction->marker || instruction->is_fetch
               || instruction->serialize || ((w[0] >> 15) & 1))
            continue;
         vector = ((w[0] >> 16) & 15) & ~xs_live_mask(&after[i], w[0] & 63);
         scalar = ((w[0] >> 20) & 15)
            & ~xs_live_mask(&after[i], (w[0] >> 8) & 63);
         if (!vector && !scalar)
            continue;
         w[0]   &= ~((uint32_t)vector << 16) & ~((uint32_t)scalar << 20);
         changed = 1;
         if (     !((w[0] >> 16) & 0xFF) && !instruction->sets_predicate
               && !xs_vector_acts((w[2] >> 24) & 31))
            w[0] = 0xFFFFFFFFu;
      }
      free(after);
      xs_close_up(ctx);
   }
}

/* What is worked out into a register only to be copied out of the
 * program is written there at once: the instructions back to the first
 * that wrote it, if between them nothing else read or wrote it and
 * nothing else went out. */
static void xs_write_out(xs_context_t *ctx)
{
   unsigned i, k;
   xs_live_t entry;
   xs_live_t *after = xs_liveness(ctx, &entry);
   if (!after)
      return;
   for (i = 0; i < ctx->count; i++)
   {
      xs_instruction_t *out = &ctx->list[i];
      const uint32_t *w     = out->words;
      unsigned mask         = (w[0] >> 16) & 15;
      unsigned index        = (w[2] >> 16) & 0xFF;
      unsigned missing      = mask;
      unsigned first        = i;
      if (     XS_GONE(out) || out->marker || out->is_fetch
            || !((w[0] >> 15) & 1) || !mask || ((w[0] >> 20) & 15)
            || (w[0] >> 26) != XS_S_RETAIN_PREV
            || ((w[2] >> 24) & 31) != XS_V_MAX || (w[2] >> 30) != 3
            || ((w[1] >> 25) & 3) || index > 63
            || ((w[2] >> 8) & 0xFF) != index
            || (xs_live_mask(&after[i], index) & mask))
         continue;
      for (k = 0; k < 4; k++)
         if ((mask & (1u << k)) && (((w[1] >> (16 + 2 * k)) & 3)
                  || ((w[1] >> (8 + 2 * k)) & 3)))
            break;
      if (k < 4)
         continue;
      for (k = i; k-- && missing;)
      {
         const xs_instruction_t *from = &ctx->list[k];
         unsigned char registers[3], masks[3];
         unsigned count, j, writes = 0;
         if (XS_GONE(from))
            continue;
         if (     from->marker || from->sets_predicate || from->barrier
               || from->alloc || (!from->is_fetch
                  && ((from->words[0] >> 15) & 1))
               || from->predicated != out->predicated)
            break;
         /* What it reads of that it makes itself is read before */
         count = xs_writes(from, registers, masks);
         for (j = 0; j < count; j++)
            if (registers[j] == index)
               writes |= masks[j];
         if (writes)
         {
            if (     from->is_fetch || (writes & ~missing) || count != 1
                  || xs_vector_acts((from->words[2] >> 24) & 31)
                  || (((from->words[0] >> 24) & 3)
                     && !((w[0] >> 24) & 3)
                     && ((from->words[0] >> 24) & 3) != 3))
               break;
            missing &= ~writes;
            first    = k;
         }
         count = xs_reads(from, registers, masks);
         for (j = 0; j < count; j++)
            if (registers[j] == index && (masks[j] & mask))
               break;
         if (j < count && !(!missing && first == k
                  && !(masks[j] & mask & ~writes)))
            break;
      }
      if (missing)
         continue;
      for (k = first; k < i; k++)
      {
         xs_instruction_t *from = &ctx->list[k];
         unsigned char registers[2], masks[2];
         if (     XS_GONE(from)
               || xs_writes(from, registers, masks) != 1
               || registers[0] != index || !(masks[0] & mask))
            continue;
         from->words[0]    = (from->words[0] & ~(uint32_t)0x00003F3F)
            | (w[0] & 0x3F) | ((w[0] & 0x3F) << 8) | 0x8000
            | (w[0] & 0x03000000u);
         from->interpolator = out->interpolator;
      }
      ctx->list[first].alloc |= out->alloc;
      out->alloc    = 0;
      out->words[0] = 0xFFFFFFFFu;
   }
   free(after);
   xs_close_up(ctx);
}

/* The registers given out anew. What is held from one place the control
 * flow goes to or from to another keeps one for as long as it is held;
 * what is made and used up between two of them gets the lowest that is
 * free meanwhile. A console's program runs on as many vertices or pixels
 * at once as their registers have room for. What arrives in a register
 * stays in it. A moment is the start, or after an instruction. */
static unsigned xs_give(uint32_t (*taken)[2], unsigned from, unsigned to,
      unsigned first)
{
   unsigned tried, i;
   for (tried = 0; tried < XS_MAX_REGISTERS; tried++)
   {
      unsigned index = (first + tried) % XS_MAX_REGISTERS;
      uint32_t bit   = (uint32_t)1 << (index & 31);
      for (i = from; i <= to && !(taken[i][index >> 5] & bit); i++)
         ;
      if (i <= to)
         continue;
      for (i = from; i <= to; i++)
         taken[i][index >> 5] |= bit;
      return index;
   }
   return XS_NO_REGISTER;
}

/* @from of @was is @to in what is made of it */
static void xs_rename(const xs_instruction_t *was,
      xs_instruction_t *instruction, unsigned from, unsigned to,
      int reads, int writes)
{
   const uint32_t *v = was->words;
   uint32_t *w       = instruction->words;
   unsigned i;
   if (was->marker)
      return;
   if (was->is_fetch)
   {
      if (reads && ((v[0] >> 5) & 63) == from)
         w[0] = (w[0] & ~((uint32_t)63 << 5)) | ((uint32_t)to << 5);
      if (writes && ((v[0] >> 12) & 63) == from && (v[1] & 0xFFF) != 0xFFF)
         w[0] = (w[0] & ~((uint32_t)63 << 12)) | ((uint32_t)to << 12);
      return;
   }
   if (reads && xs_scalar_mixed(was) && xs_mixed_register(v) == from)
      xs_set_mixed_register(w, to);
   for (i = 0; reads && i < (xs_scalar_mixed(was) ? 2u : 3u); i++)
      if (     ((v[2] >> (31 - i)) & 1) && xs_places(was, i)
            && ((v[2] >> (16 - 8 * i)) & 63) == from)
         w[2] = (w[2] & ~((uint32_t)63 << (16 - 8 * i)))
            | ((uint32_t)to << (16 - 8 * i));
   if (!writes || ((v[0] >> 15) & 1))
      return;
   if (((v[0] >> 16) & 15) && (v[0] & 63) == from)
      w[0] = (w[0] & ~(uint32_t)63) | to;
   if (((v[0] >> 20) & 15) && ((v[0] >> 8) & 63) == from)
      w[0] = (w[0] & ~((uint32_t)63 << 8)) | ((uint32_t)to << 8);
}

static int xs_wrote(const xs_instruction_t *instruction, unsigned index)
{
   unsigned char registers[2], masks[2];
   unsigned count = xs_writes(instruction, registers, masks);
   while (count)
      if (registers[--count] == index)
         return 1;
   return 0;
}

/* With @apart each is given the next after the one before it instead, so
 * that two values share one only where there are no more: what is done
 * in which order then goes by the values alone. */
static void xs_registers(xs_context_t *ctx, int apart)
{
   unsigned i, j, k, r;
   unsigned given = ctx->shader->is_vertex ? 1 : ctx->shader->input_count;
   xs_live_t entry;
   xs_live_t *after    = xs_liveness(ctx, &entry);
   uint32_t (*taken)[2] = (uint32_t (*)[2])calloc(ctx->count + 2,
         sizeof(*taken));
   /* The first and last instruction each register is another one for,
    * and which: worked out before anything is changed */
   unsigned char *written = (unsigned char*)malloc(ctx->count + 1);
   xs_instruction_t *made = (xs_instruction_t*)malloc(
         (ctx->count + 1) * sizeof(*made));
   unsigned highest       = 0;
   unsigned next          = given;
   if (!after || !taken || !written || !made)
   {
      if (after)
         xs_fail(ctx, "out of memory", ctx->count);
      free(after);
      free(taken);
      free(written);
      free(made);
      return;
   }
   if (!ctx->shader->is_vertex && ctx->shader->reads_pixel_position)
      given = ctx->shader->pixel_position_register + 1;
   /* What nothing goes by names the first register */
   for (i = 0; i < ctx->count; i++)
   {
      uint32_t *w = ctx->list[i].words;
      if (ctx->list[i].marker || ctx->list[i].is_fetch)
         continue;
      for (j = 0; j < (xs_scalar_mixed(&ctx->list[i]) ? 2u : 3u); j++)
         if (((w[2] >> (31 - j)) & 1) && !xs_places(&ctx->list[i], j))
         {
            w[1] &= ~((uint32_t)0xFF << (16 - 8 * j))
               & ~((uint32_t)1 << (26 - j));
            w[2] &= ~((uint32_t)0xFF << (16 - 8 * j));
         }
      if ((w[0] >> 15) & 1)
         continue;
      if (!((w[0] >> 16) & 15))
         w[0] &= ~(uint32_t)63;
      if (!((w[0] >> 20) & 15))
         w[0] &= ~(uint32_t)(63 << 8);
   }
   memcpy(made, ctx->list, ctx->count * sizeof(*made));
   /* All that arrives is there at the start */
   for (r = 0; r < given; r++)
      taken[0][r >> 5] |= (uint32_t)1 << (r & 31);
   /* Twice over: what is held across the control flow, then the rest */
   for (k = 0; k < 2; k++)
      for (r = 0; r < XS_MAX_REGISTERS; r++)
      {
         /* The moments it is held, but for those of its own spans */
         unsigned index = XS_NO_REGISTER;
         int held       = xs_live_mask(&entry, r) != 0;
         int any        = held;
         memset(written, 0, ctx->count + 1);
         for (i = 0; i < ctx->count; i++)
         {
            const xs_instruction_t *instruction = &ctx->list[i];
            unsigned char registers[2], masks[2];
            unsigned count = xs_writes(instruction, registers, masks);
            unsigned end;
            for (j = 0; j < count && registers[j] != r; j++)
               ;
            if (j == count || (i && xs_live_mask(&after[i - 1], r))
                  || (!i && held))
            {
               if (xs_live_mask(&after[i], r) || j < count)
               {
                  written[i] = 1;      /* held across, or for longer */
                  any        = 1;
               }
               continue;
            }
            /* New here: until when, and does the control flow go
             * anywhere before */
            for (end = i; end < ctx->count && !ctx->list[end].marker
                  && xs_live_mask(&after[end], r); end++)
               ;
            if (end < ctx->count && !ctx->list[end].marker)
            {
               if (k)
               {
                  unsigned to = xs_give(taken, i + 1,
                        end > i && !xs_wrote(&ctx->list[end], r)
                        ? end : end + 1, apart ? next : 0);
                  if (to == XS_NO_REGISTER)
                     goto full;
                  for (j = i; j <= end; j++)
                     xs_rename(&ctx->list[j], &made[j], r, to,
                           j > i, 1);
                  next = to + 1;
                  if (to > highest)
                     highest = to;
               }
               /* The last to read it may write it anew: the same span */
               i = end;
               continue;
            }
            written[i] = 1;
            any        = 1;
         }
         if (k || !any)
            continue;
         /* One register for all of those moments */
         for (index = r < given && held ? r : 0;
               index < XS_MAX_REGISTERS; index++)
         {
            uint32_t bit = (uint32_t)1 << (index & 31);
            if (r < given && held)
               break;
            if (held && index < given)
               continue;
            for (i = 0; i < ctx->count && !(written[i]
                     && (taken[i + 1][index >> 5] & bit)); i++)
               ;
            if (i == ctx->count)
               break;
         }
         if (index == XS_MAX_REGISTERS)
            goto full;
         for (i = 0; i < ctx->count; i++)
            if (written[i])
               taken[i + 1][index >> 5] |= (uint32_t)1 << (index & 31);
         if (held)
            taken[0][index >> 5] |= (uint32_t)1 << (index & 31);
         for (i = 0; i < ctx->count; i++)
         {
            int was = i ? written[i - 1] : held;
            xs_rename(&ctx->list[i], &made[i], r, index, was, written[i]);
         }
         if (index > highest)
            highest = index;
      }
   memcpy(ctx->list, made, ctx->count * sizeof(*made));
   ctx->highest = highest;
   if (given && given - 1 > ctx->highest)
      ctx->highest = given - 1;
full:
   free(after);
   free(taken);
   free(written);
   free(made);
}

/* What has to wait for fetches: one whose coordinates are what one right
 * before it brings; a level or a gradient for the next, right after
 * another fetch; and the control flow going elsewhere, which an
 * instruction that does nothing else waits for, as the console compiler
 * has it. */
static void xs_waits(xs_context_t *ctx)
{
   unsigned i, j;
   ctx->predicating = 0;
   for (i = 1; i < ctx->count && !ctx->failed; i++)
   {
      xs_instruction_t *instruction = &ctx->list[i];
      if (!ctx->list[i - 1].is_fetch)
         continue;
      if (instruction->marker)
      {
         xs_instruction_t waiting = *xs_append(ctx);
         if (ctx->failed)
            return;
         waiting.serialize = 1;
         waiting.barrier   = 1;
         memmove(&ctx->list[i + 1], &ctx->list[i],
               (ctx->count - 1 - i) * sizeof(waiting));
         ctx->list[i]      = waiting;
         continue;
      }
      if (!instruction->is_fetch)
         continue;
      if (     (instruction->words[1] & 0xFFF) == 0xFFF
            && (ctx->list[i - 1].words[1] & 0xFFF) != 0xFFF)
         instruction->serialize = 1;
      for (j = i; j && ctx->list[j - 1].is_fetch
            && !ctx->list[j].serialize; j--)
         if (     (ctx->list[j - 1].words[1] & 0xFFF) != 0xFFF
               && ((ctx->list[j - 1].words[0] >> 12) & 63)
               == ((instruction->words[0] >> 5) & 63))
            instruction->serialize = 1;
   }
}

/* Bytecode for a PC has an operation on two components in two
 * instructions where its swizzles could not say it in one (shader
 * model 2 allows few). Two instructions up to eight apart that do the
 * same operation into the same register, on components of the same
 * registers, become one where nothing is in the way of it. */
static void xs_widen(xs_context_t *ctx)
{
   unsigned j, k;
   for (j = 1; j < ctx->count; j++)
   {
      xs_instruction_t *later = &ctx->list[j];
      unsigned step;
      if (later->words[0] == 0xFFFFFFFFu || !xs_vector_only(later))
      {
         /* Three operands, with the scalar half idle, as well */
         const uint32_t *w = later->words;
         if (     later->words[0] == 0xFFFFFFFFu || !xs_movable(later)
               || !((w[0] >> 16) & 15) || ((w[0] >> 20) & 15)
               || (w[0] >> 26) != XS_S_RETAIN_PREV)
            continue;
      }
      if (!xs_componentwise((later->words[2] >> 24) & 31))
         continue;
      for (step = 1; step <= 8 && step <= j; step++)
      {
         xs_instruction_t *earlier = &ctx->list[j - step];
         uint32_t mask_later, swizzles;
         if (earlier->words[0] == 0xFFFFFFFFu && !earlier->marker)
            continue;
         if (     earlier->marker || earlier->sets_predicate
               || earlier->barrier || earlier->is_fetch
               || earlier->predicated != later->predicated)
            break;
         mask_later   = (later->words[0] >> 16) & 15;
         /* The same but for the components written and where each is
          * taken from. A component both write is the later one's, as
          * it was */
         if (     xs_movable(earlier)
               && !((earlier->words[0] ^ later->words[0]) & 0xFFF0FFFFu)
               && !((earlier->words[1] ^ later->words[1]) & 0xFF000000u)
               && earlier->words[2] == later->words[2]
               && !xs_feeds(earlier, later) && !xs_feeds(later, earlier))
         {
            swizzles = earlier->words[1];
            for (k = 0; k < 4; k++)
               if (mask_later & (1u << k))
               {
                  uint32_t places = (uint32_t)0x00030303 << (2 * k);
                  swizzles = (swizzles & ~places)
                     | (later->words[1] & places);
               }
            earlier->words[1]  = swizzles;
            earlier->words[0] |= mask_later << 16;
            later->words[0]    = 0xFFFFFFFFu;
            break;
         }
         if (     xs_feeds(earlier, later) || xs_feeds(later, earlier)
               || xs_same_target(earlier, later))
            break;
      }
   }
   xs_close_up(ctx);
}

/* An addition, multiplication, minimum or maximum that makes a single
 * component, as a scalar operation: of two components of the same
 * register or constant, or of a constant and a register. A scalar one
 * has one sign and one absolute value for the both of them. */
static int xs_as_scalar(const xs_instruction_t *instruction,
      xs_instruction_t *made)
{
   const uint32_t *w = instruction->words;
   unsigned vector   = (w[2] >> 24) & 31;
   unsigned mask     = (w[0] >> 16) & 15;
   unsigned place    = mask == 1 ? 0 : mask == 2 ? 1 : mask == 4 ? 2 : 3;
   unsigned a, b, scalar;
   uint32_t swizzle, operand, negate;
   int is_a, is_b;           /* in a register */
   int negate_a, negate_b;
   if (     !xs_vector_only(instruction) || !mask || (mask & (mask - 1))
         || (   vector != XS_V_ADD && vector != XS_V_MUL
             && vector != XS_V_MIN && vector != XS_V_MAX))
      return 0;
   a        = (((w[1] >> (16 + 2 * place)) & 3) + place) & 3;
   b        = (((w[1] >> (8 + 2 * place)) & 3) + place) & 3;
   is_a     = (w[2] >> 31) & 1;
   is_b     = (w[2] >> 30) & 1;
   negate_a = (w[1] >> 26) & 1;
   negate_b = (w[1] >> 25) & 1;
   if (is_a == is_b && !(((w[2] >> 16) ^ (w[2] >> 8)) & 0xFF))
   {
      /* The first where the fourth place takes it, the second where
       * the first one does */
      scalar = vector == XS_V_ADD ? XS_S_ADD
         : vector == XS_V_MUL ? XS_S_MUL
         : vector == XS_V_MIN ? XS_S_MIN : XS_S_MAX;
      if (negate_a != negate_b)
      {
         if (vector != XS_V_ADD)
            return 0;
         scalar = XS_S_SUB;
      }
      swizzle = ((uint32_t)((a - 3) & 3) << 6) | b;
      operand = ((w[2] >> 16) & 0xFF) | (is_a ? (uint32_t)1 << 29 : 0);
      negate  = (uint32_t)negate_a << 24;
   }
   else if (is_a != is_b)
   {
      unsigned index    = (w[2] >> (is_a ? 16 : 8)) & 0xFF;
      unsigned constant = (w[2] >> (is_a ? 8 : 16)) & 0xFF;
      int negate_c      = is_a ? negate_b : negate_a;
      if ((index & 0x80) || (vector != XS_V_ADD && vector != XS_V_MUL))
         return 0;
      scalar = vector == XS_V_MUL ? XS_S_MULC : XS_S_ADDC;
      if (negate_a != negate_b)
      {
         if (vector != XS_V_ADD)
            return 0;
         scalar = XS_S_SUBC;
      }
      swizzle = ((uint32_t)(((is_a ? b : a) - 3) & 3) << 6)
         | (is_a ? a : b);
      operand = constant;
      negate  = (uint32_t)negate_c << 24;
      *made   = *instruction;
      made->words[0] = scalar << 26;
      made->words[1] = swizzle;
      made->words[2] = operand;
      xs_set_mixed_register(made->words, index);
      scalar  = made->words[0] >> 26;
      swizzle = made->words[1];
      operand = made->words[2];
   }
   else
      return 0;
   *made          = *instruction;
   /* The vector half: the greater of nothing in particular */
   made->words[0] = (w[0] & 0x0300803Fu) | ((w[0] & 63) << 8)
      | ((uint32_t)mask << 20) | ((uint32_t)scalar << 26);
   made->words[1] = (w[1] & 0xF8000000u) | negate | swizzle;
   made->words[2] = ((uint32_t)XS_V_MAX << 24) | 0xC0000000u | operand;
   return 1;
}

/* A scalar copy or fraction of one component, as a vector operation */
static int xs_as_vector(const xs_instruction_t *instruction,
      xs_instruction_t *made)
{
   const uint32_t *w = instruction->words;
   unsigned scalar   = w[0] >> 26;
   unsigned from     = (((w[1] >> 6) & 3) + 3) & 3;
   unsigned operand  = w[2] & 0xFF;
   uint32_t swizzle  = 0;
   unsigned i;
   if (     !xs_scalar_only(instruction)
         || (scalar != XS_S_FRC && (scalar != XS_S_MAX
               || (w[1] & 3) != from)))
      return 0;
   for (i = 0; i < 4; i++)
      swizzle |= (uint32_t)((from - i) & 3) << (2 * i);
   *made          = *instruction;
   made->words[0] = (w[0] & 0x03008000u) | ((w[0] >> 8) & 63)
      | (((w[0] >> 20) & 15) << 16)
      | ((uint32_t)XS_S_RETAIN_PREV << 26);
   made->words[1] = (w[1] & 0xF8000000u) | (swizzle << 16) | (swizzle << 8)
      | (((w[1] >> 24) & 1) ? 0x06000000u : 0);
   made->words[2] = ((uint32_t)(scalar == XS_S_FRC ? XS_V_FRC : XS_V_MAX)
         << 24) | ((uint32_t)operand << 16) | ((uint32_t)operand << 8)
      | (((w[2] >> 29) & 1) ? 0xE0000000u : 0);
   return 1;
}

/* @scalar into the idle half of @vector: that and the third operand are
 * its */
static void xs_join(xs_instruction_t *vector, const xs_instruction_t *scalar)
{
   uint32_t *w       = vector->words;
   const uint32_t *v = scalar->words;
   w[0] = (w[0] & 0x010F80FFu) | (v[0] & 0xFEF03F00u);
   w[1] = (w[1] & ~(uint32_t)0x010000FF) | (v[1] & 0x010000FF);
   w[2] = (w[2] & ~(uint32_t)0x200000FF) | (v[2] & 0x200000FF);
}

/* Whether the two can be one instruction, which each of them reads
 * before either writes: @first is the vector half and @second the
 * scalar one, turned into such where they have to be */
static int xs_together(const xs_instruction_t *first,
      const xs_instruction_t *second, xs_instruction_t *made)
{
   xs_instruction_t scalar;
   if (     xs_same_target(first, second)
         || ((first->words[0] ^ second->words[0]) & 0x8000)
         || (   (first->words[0] & 0x8000)
             && ((first->words[0] ^ second->words[0]) & 0x3F)))
      return 0;
   if (xs_vector_only(first))
      *made  = *first;
   else if (!xs_as_vector(first, made))
      return 0;
   if (xs_scalar_only(second))
      scalar = *second;
   else if (!xs_as_scalar(second, &scalar))
      return 0;
   xs_join(made, &scalar);
   made->alloc |= second->alloc;
   return 1;
}

/* The most instructions looked at together */
#define XS_WINDOW 96

/* A stretch of arithmetic in another order: by how much waits for each
 * or as it was, two at a time where they go together. @before is a bit for each one
 * that has to be before, and @with for those of them that may as well be
 * in the same instruction. */
static void xs_order(xs_instruction_t *list, unsigned count,
      int by_waiting, uint32_t (*before)[XS_WINDOW / 32],
      uint32_t (*with)[XS_WINDOW / 32])
{
   xs_instruction_t made[XS_WINDOW];
   unsigned waiting[XS_WINDOW];
   uint32_t done[XS_WINDOW / 32];
   unsigned i, j, placed = 0, left = count;
   for (i = 0; i < count; i++)
      for (j = 0; j < XS_WINDOW / 32; j++)
         before[i][j] = with[i][j] = 0;
   for (i = 0; i < count; i++)
      for (j = 0; j < i; j++)
      {
         uint32_t bit = (uint32_t)1 << (j & 31);
         int exported = ((list[i].words[0] & list[j].words[0]) >> 15) & 1;
         if (xs_feeds(&list[j], &list[i]) || xs_same_target(&list[j], &list[i])
               || (exported && (list[i].alloc || list[j].alloc
                     || ((list[i].words[0] ^ list[j].words[0]) & 0x3F))))
            before[i][j >> 5] |= bit;
         else if (xs_feeds(&list[i], &list[j]))
         {
            before[i][j >> 5] |= bit;
            with[i][j >> 5]   |= bit;
         }
      }
   for (i = count; i--;)
   {
      waiting[i] = 0;
      for (j = i + 1; j < count; j++)
         if (     (before[j][i >> 5] & ~with[j][i >> 5]
                  & ((uint32_t)1 << (i & 31)))
               && waiting[j] + 1 > waiting[i])
            waiting[i] = waiting[j] + 1;
   }
   memset(done, 0, sizeof(done));
   while (left)
   {
      unsigned best = count, mate = count;
      xs_instruction_t both;
      for (i = 0; i < count; i++)
      {
         if (done[i >> 5] & ((uint32_t)1 << (i & 31)))
            continue;
         for (j = 0; j < XS_WINDOW / 32 && !(before[i][j] & ~done[j]); j++)
            ;
         if (j == XS_WINDOW / 32
               && (best == count
                  || (by_waiting && waiting[i] > waiting[best])))
            best = i;
      }
      /* One that can go with it: ready as well, or only for its having
       * been read by then */
      for (i = 0; i < count; i++)
      {
         uint32_t also[XS_WINDOW / 32];
         xs_instruction_t tried;
         if (i == best || (done[i >> 5] & ((uint32_t)1 << (i & 31))))
            continue;
         for (j = 0; j < XS_WINDOW / 32; j++)
            also[j] = done[j];
         if (with[i][best >> 5] & ((uint32_t)1 << (best & 31)))
            also[best >> 5] |= (uint32_t)1 << (best & 31);
         for (j = 0; j < XS_WINDOW / 32 && !(before[i][j] & ~also[j]); j++)
            ;
         if (     j < XS_WINDOW / 32
               || (mate != count && waiting[i] <= waiting[mate]))
            continue;
         if (     xs_together(&list[best], &list[i], &tried)
               || xs_together(&list[i], &list[best], &tried))
         {
            mate = i;
            both = tried;
         }
      }
      made[placed++]    = mate == count ? list[best] : both;
      done[best >> 5]  |= (uint32_t)1 << (best & 31);
      left--;
      if (mate != count)
      {
         done[mate >> 5] |= (uint32_t)1 << (mate & 31);
         left--;
      }
   }
   memcpy(list, made, placed * sizeof(*list));
   for (i = placed; i < count; i++)
   {
      memset(&list[i], 0, sizeof(list[i]));
      list[i].words[0]     = 0xFFFFFFFFu;
      list[i].interpolator = XS_NO_REGISTER;
   }
}

static void xs_arrange(xs_context_t *ctx, int by_waiting)
{
   uint32_t before[XS_WINDOW][XS_WINDOW / 32];
   uint32_t with[XS_WINDOW][XS_WINDOW / 32];
   unsigned first = 0;
   while (first < ctx->count)
   {
      unsigned count = 0;
      while (     first + count < ctx->count && count < XS_WINDOW
               && xs_movable(&ctx->list[first + count])
               && ctx->list[first + count].predicated
               == ctx->list[first].predicated)
         count++;
      if (count > 1)
         xs_order(&ctx->list[first], count, by_waiting, before, with);
      first += count ? count : 1;
   }
   xs_close_up(ctx);
}

/* A Xenos instruction is a vector operation and a scalar one at once,
 * each with a destination of its own. The translation makes one or
 * the other: here a scalar
 * one is put into a vector one's idle half, up to eight instructions
 * away, where neither reads what the other writes and nothing
 * between them is in the way. With @converting a vector operation that
 * could be a scalar one is taken for that, and a scalar copy for a
 * vector one. */
static void xs_pair(xs_context_t *ctx, int converting)
{
   unsigned j;
   for (j = 0; j < ctx->count; j++)
   {
      xs_instruction_t *given  = &ctx->list[j];
      xs_instruction_t *scalar = given;
      xs_instruction_t turned;
      int direction;
      if (XS_GONE(given))
         continue;
      if (!xs_scalar_only(given))
      {
         if (!converting || !xs_as_scalar(given, &turned))
            continue;
         scalar = &turned;
      }
      for (direction = -1; direction <= 1 && given->words[0] != 0xFFFFFFFFu;
            direction += 2)
      {
         unsigned step;
         for (step = 1; step <= 8; step++)
         {
            xs_instruction_t *other;
            xs_instruction_t vector;
            if (direction < 0 ? step > j : j + step >= ctx->count)
               break;
            other = &ctx->list[direction < 0 ? j - step : j + step];
            /* One already put elsewhere */
            if (other->words[0] == 0xFFFFFFFFu && !other->marker)
               continue;
            if (     other->marker || other->sets_predicate
                  || other->barrier
                  || other->predicated != scalar->predicated)
               break;
            /* Two scalar ones, one of which could as well be a vector */
            if (converting && xs_as_vector(other, &vector)
                  && !xs_same_target(other, scalar)
                  && !xs_feeds(other, scalar) && !xs_feeds(scalar, other)
                  && ((other->words[0] ^ scalar->words[0]) & 0x8000) == 0
                  && (   !(other->words[0] & 0x8000)
                      || ((other->words[0] ^ scalar->words[0]) & 0x3F) == 0))
               *other = vector;
            if (     xs_vector_only(other)
                  && ((other->words[0] ^ scalar->words[0]) & 0x8000) == 0
                  && (   !(other->words[0] & 0x8000)
                      || ((other->words[0] ^ scalar->words[0]) & 0x3F) == 0)
                  && !xs_same_target(other, scalar)
                  && !xs_feeds(other, scalar) && !xs_feeds(scalar, other))
            {
               xs_join(other, scalar);
               /* An alloc it asked for is still made where it stood:
                * what it was moved past may write the same kind */
               if (scalar->alloc)
               {
                  unsigned next = direction < 0 ? j - step : j + 1;
                  while (     ctx->list[next].words[0] == 0xFFFFFFFFu
                           && !ctx->list[next].marker)
                     next++;
                  ctx->list[next].alloc |= scalar->alloc;
               }
               given->words[0] = 0xFFFFFFFFu;
               break;
            }
            /* Past this one only if neither needs the other */
            if (     xs_feeds(other, scalar) || xs_feeds(scalar, other)
                  || xs_same_target(other, scalar))
               break;
            /* A fetch ends an exec: nothing is moved across one */
            if (other->is_fetch)
               break;
         }
      }
   }
   xs_close_up(ctx);
}

/* Two halves to an instruction, in each of the ways there are here, and
 * the one that costs least kept. A register is taken for one part in 64
 * of a program's instructions: a rule of thumb, for how many vertices or
 * pixels the console has room for at once. */
static void xs_shorten(xs_context_t *ctx)
{
   unsigned way;
   unsigned long best_cost = 0;
   unsigned best_real      = 0;
   unsigned best_highest   = 0;
   unsigned best_count     = 0;
   unsigned count          = ctx->count;
   unsigned real           = ctx->real;
   size_t bytes            = count * sizeof(*ctx->list);
   xs_instruction_t *given = (xs_instruction_t*)malloc(bytes);
   xs_instruction_t *best  = (xs_instruction_t*)malloc(bytes);
   if (!given || !best)
   {
      free(given);
      free(best);
      xs_fail(ctx, "out of memory", count);
      return;
   }
   memcpy(given, ctx->list, bytes);
   for (way = 0; way < 5 && !ctx->failed; way++)
   {
      unsigned long cost;
      memcpy(ctx->list, given, bytes);
      ctx->count = count;
      ctx->real  = real;
      if (!way)
      {
         xs_pair(ctx, 0);
         xs_pair(ctx, 1);
      }
      else
      {
         if (way & 1)
            xs_registers(ctx, 1);
         xs_arrange(ctx, way > 2);
      }
      xs_registers(ctx, 0);
      cost = (unsigned long)ctx->real * (65 + ctx->highest);
      if (way && cost >= best_cost)
         continue;
      best_cost    = cost;
      best_real    = ctx->real;
      best_highest = ctx->highest;
      best_count   = ctx->count;
      memcpy(best, ctx->list, best_count * sizeof(*best));
   }
   memcpy(ctx->list, best, best_count * sizeof(*best));
   ctx->count   = best_count;
   ctx->real    = best_real;
   ctx->highest = best_highest;
   free(given);
   free(best);
}

/* More bits into a control flow instruction already written */
static void xs_control_or(uint32_t *code, unsigned index, uint32_t low)
{
   uint32_t *pair = code + (index / 2) * 3;
   if (index & 1)
   {
      pair[1] |= low << 16;
      pair[2] |= low >> 16;
   }
   else
      pair[0] |= low;
}

/* An alloc inside a loop would be made on every turn, and one inside
 * a branch not at all where the branch is not taken: it is made before
 * the outermost loop or branch it is in. */
static void xs_hoist_allocs(xs_context_t *ctx)
{
   unsigned i;
   unsigned depth = 0;
   unsigned outer = 0;
   for (i = 0; i < ctx->count; i++)
   {
      xs_instruction_t *instruction = &ctx->list[i];
      if (     instruction->marker == XS_LOOP_START
            || instruction->marker == XS_IF_START)
      {
         if (!depth++)
            outer = i;
      }
      else if (   instruction->marker == XS_LOOP_END
               || instruction->marker == XS_IF_END)
         depth--;
      else if (depth && instruction->alloc)
      {
         ctx->list[outer].alloc |= instruction->alloc;
         instruction->alloc      = 0;
      }
   }
}

/* The control flow in front of the instructions: an exec for up to six
 * of them, the last one ending the program, an alloc before the first
 * write of each kind of output, and a loop's two ends, each naming the
 * control flow instruction after the other. An exec ends after its
 * fetches, so that what reads them is in a later one, and after an
 * instruction that sets the predicate. With @code NULL, only counted. */
static unsigned xs_schedule(xs_context_t *ctx, uint32_t *code,
      unsigned first)
{
   unsigned at    = 0;
   unsigned made  = 0;
   unsigned real  = 0;
   unsigned depth = 0;
   unsigned starts[XS_MAX_LOOPS];
   unsigned jumps[32];        /* each open branch's jump still to aim */
   unsigned open  = 0;
   int ended      = 0;
   while (at < ctx->count)
   {
      unsigned count    = 0;
      uint32_t sequence = 0;
      unsigned fetched  = 0;  /* which of them fetch a vertex */
      unsigned clean    = 1;
      unsigned alloc    = ctx->list[at].alloc;
      if (alloc & XS_ALLOC_POSITION)
      {
         if (code)
            xs_control(code, made, 0, 0xC000 | (1u << 9));
         made++;
      }
      if (alloc & XS_ALLOC_PARAMS)
      {
         /* Interpolators and colours are the same kind */
         if (code)
            xs_control(code, made, 0, 0xC000 | (2u << 9));
         made++;
      }
      if (ctx->list[at].marker == XS_LOOP_START)
      {
         if (code)
            xs_control(code, made, (uint32_t)ctx->list[at].constant << 16,
                  0x7000);
         starts[depth++] = made++;
         at++;
         continue;
      }
      if (ctx->list[at].marker == XS_LOOP_END)
      {
         unsigned start = starts[--depth];
         if (code)
         {
            /* Back to the loop's first, and past this from its start */
            xs_control(code, made, (start + 1)
                  | ((uint32_t)ctx->list[at].constant << 16)
                  | (ctx->list[at].breaks ? 0x200000u : 0),
                  ctx->list[at].breaks ? 0x8000 : 0x8400);
            xs_control_or(code, start, made + 1);
         }
         made++;
         at++;
         continue;
      }
      if (ctx->list[at].marker == XS_IF_START)
      {
         /* Past what follows where the bool is not set */
         if (code)
            xs_control(code, made, 0,
                  0xB000 | ((unsigned)ctx->list[at].constant << 2)
                  /* Taken where the bool is that */
                  | (ctx->list[at].if_not ? 0x400u : 0));
         jumps[open++] = made++;
         at++;
         continue;
      }
      if (ctx->list[at].marker == XS_IF_ELSE)
      {
         /* From the end of that over the else, which the first jump
          * lands on */
         if (code)
         {
            xs_control(code, made, 0x2000, 0xB000);
            xs_control_or(code, jumps[open - 1], made + 1);
         }
         jumps[open - 1] = made++;
         at++;
         continue;
      }
      if (ctx->list[at].marker == XS_IF_END)
      {
         if (code)
            xs_control_or(code, jumps[open - 1], made);
         open--;
         at++;
         continue;
      }
      while (count < 6 && at + count < ctx->count)
      {
         const xs_instruction_t *instruction = &ctx->list[at + count];
         if (instruction->marker)
            break;
         if (count && (   instruction->alloc
                       || instruction[-1].sets_predicate
                       || (instruction[-1].is_fetch
                           && !instruction->is_fetch
                           && !instruction->serialize)))
            break;
         if (instruction->serialize)
            sequence |= (uint32_t)2 << (2 * count);
         if (instruction->is_fetch)
            sequence |= (uint32_t)1 << (2 * count);
         if (instruction->is_vertex_fetch)
            fetched  |= 1u << count;
         if (instruction->sets_predicate)
            clean     = 0;
         count++;
      }
      ended = at + count == ctx->count;
      if (code)
         xs_control(code, made,
               (first + real) | ((uint32_t)count << 12) | (sequence << 16)
               | ((uint32_t)(fetched & 0xF) << 28),
               (ended ? 0x2000 : 0x1000) | (clean << 9) | (fetched >> 4));
      made++;
      real += count;
      at   += count;
   }
   /* A loop was the last of it: an end with nothing more to run */
   if (!ended)
   {
      if (code)
         xs_control(code, made, first + real, 0x2000 | (1u << 9));
      made++;
   }
   return made;
}

/* A program with its subroutines written out where they are called, and
 * of a branch on a bool that it defines itself the side that runs. */
typedef struct xs_flat
{
   xs_context_t *ctx;
   const uint32_t *from;
   size_t count;
   uint32_t *to;              /* or NULL, to count */
   size_t made;
   unsigned bools_known;      /* a bit for each it defines, */
   unsigned bools_set;        /* and for each of those that is set */
} xs_flat_t;

static void xs_flat_put(xs_flat_t *flat, uint32_t token)
{
   if (flat->made >= XS_MAX_TOKENS)
      xs_fail(flat->ctx, "subroutines called too often", XS_MAX_TOKENS);
   else
   {
      if (flat->to)
         flat->to[flat->made] = token;
      flat->made++;
   }
}

/* Whether the bool @token names is one the program defines, and into
 * @runs what a branch on it does then */
static int xs_flat_known(const xs_flat_t *flat, uint32_t token, int *runs)
{
   unsigned type = ((token >> 28) & 7) | ((token >> 8) & 0x18);
   unsigned bit  = 1u << (token & 15);
   if (     type != XS_D3D9_CONSTBOOL || (token & 0x7FF) > 15
         || !(flat->bools_known & bit))
      return 0;
   *runs = (flat->bools_set & bit) != 0;
   if (((token >> 24) & 0xF) == 13)
      *runs = !*runs;
   return 1;
}

/* From @at to the end of the program or of the subroutine it is in */
static void xs_flat_run(xs_flat_t *flat, size_t at, unsigned calls)
{
   xs_context_t *ctx = flat->ctx;
   unsigned char known[64];   /* each open if: whether it was decided */
   unsigned open     = 0;
   unsigned dropping = 0;     /* the open ifs from the first left out in */
   while (at < flat->count && !ctx->failed)
   {
      uint32_t token  = flat->from[at];
      unsigned opcode = token & 0xFFFF;
      size_t words    = opcode == XS_D3D9_COMMENT ? (token >> 16) & 0x7FFF
         : (token >> 24) & 0xF;
      const uint32_t *p = &flat->from[at + 1];
      size_t i;
      int runs          = 0;
      if (     opcode == XS_D3D9_END || opcode == XS_D3D9_RET
            || opcode == XS_D3D9_LABEL)
      {
         if (open)
            xs_fail(ctx, "a branch or loop is left open", open);
         return;
      }
      if (at + words >= flat->count)
         break;
      at += 1 + words;
      if (opcode == XS_D3D9_IF || opcode == XS_D3D9_IFC)
      {
         if (open == sizeof(known))
         {
            xs_fail(ctx, "branches nested too deep", open);
            return;
         }
         known[open++] = 0;
         if (!dropping && opcode == XS_D3D9_IF && words == 1
               && xs_flat_known(flat, p[0], &runs))
         {
            known[open - 1] = 1;
            if (!runs)
               dropping     = open;
            continue;
         }
      }
      else if ((opcode == XS_D3D9_ELSE || opcode == XS_D3D9_ENDIF) && open)
      {
         int decided = known[open - 1];
         int here    = dropping == open;
         if (opcode == XS_D3D9_ENDIF)
            open--;
         /* (none is decided inside of what is left out) */
         if (decided)
         {
            /* The other side, or what comes after both */
            dropping = opcode == XS_D3D9_ELSE && !here ? open : 0;
            continue;
         }
      }
      if (dropping)
         continue;
      if (opcode == XS_D3D9_CALL || opcode == XS_D3D9_CALLNZ)
      {
         size_t label = 1;
         int asks     = opcode == XS_D3D9_CALLNZ;
         if (words != (asks ? 2u : 1u)
               || (((p[0] >> 28) & 7) | ((p[0] >> 8) & 0x18))
                  != XS_D3D9_LABELS)
         {
            xs_fail(ctx, "a call that names no label", opcode);
            return;
         }
         if (calls == XS_MAX_CALLS)
         {
            xs_fail(ctx, "subroutines nested too deep", calls);
            return;
         }
         if (asks && xs_flat_known(flat, p[1], &runs))
         {
            if (!runs)
               continue;
            asks = 0;
         }
         while (label < flat->count)
         {
            uint32_t found = flat->from[label];
            if ((found & 0xFFFF) == XS_D3D9_END)
               label = flat->count;
            else if ((found & 0xFFFF) == XS_D3D9_LABEL
                  && label + 1 < flat->count
                  && (flat->from[label + 1] & 0x7FF) == (p[0] & 0x7FF))
               break;
            else
               label += 1 + ((found & 0xFFFF) == XS_D3D9_COMMENT
                     ? (found >> 16) & 0x7FFF : (found >> 24) & 0xF);
         }
         if (label >= flat->count)
         {
            xs_fail(ctx, "a call of a label there is none of", p[0] & 0x7FF);
            return;
         }
         if (asks)
         {
            xs_flat_put(flat, XS_D3D9_IF | (1u << 24));
            xs_flat_put(flat, p[1]);
         }
         xs_flat_run(flat, label + 2, calls + 1);
         if (asks)
            xs_flat_put(flat, XS_D3D9_ENDIF);
         continue;
      }
      xs_flat_put(flat, token);
      for (i = 0; i < words; i++)
         xs_flat_put(flat, p[i]);
   }
}

/* @tokens without calls and decided branches, or NULL where they have
 * none. To be freed. */
static uint32_t *xs_flatten(xs_context_t *ctx, const uint32_t *tokens,
      size_t token_count, size_t *made)
{
   xs_flat_t flat;
   size_t at = 1;
   int needed = 0;
   memset(&flat, 0, sizeof(flat));
   flat.ctx   = ctx;
   flat.from  = tokens;
   flat.count = token_count;
   while (at < token_count && (tokens[at] & 0xFFFF) != XS_D3D9_END)
   {
      unsigned opcode = tokens[at] & 0xFFFF;
      if (opcode == XS_D3D9_COMMENT)
      {
         at += 1 + ((tokens[at] >> 16) & 0x7FFF);
         continue;
      }
      if (opcode == XS_D3D9_DEFB && at + 2 < token_count)
      {
         unsigned bit = 1u << (tokens[at + 1] & 15);
         flat.bools_known |= bit;
         if (tokens[at + 2])
            flat.bools_set |= bit;
         needed = 1;
      }
      if (     opcode == XS_D3D9_CALL || opcode == XS_D3D9_CALLNZ
            || opcode == XS_D3D9_RET  || opcode == XS_D3D9_LABEL)
         needed = 1;
      at += 1 + ((tokens[at] >> 24) & 0xF);
   }
   if (!needed)
      return NULL;
   /* Once to count and once to write */
   for (;;)
   {
      flat.made = 0;
      xs_flat_put(&flat, tokens[0]);
      xs_flat_run(&flat, 1, 0);
      xs_flat_put(&flat, XS_D3D9_END);
      if (ctx->failed)
      {
         free(flat.to);
         return NULL;
      }
      if (flat.to)
         break;
      flat.to = (uint32_t*)malloc(flat.made * sizeof(uint32_t));
      if (!flat.to)
      {
         xs_fail(ctx, "out of memory", (unsigned)flat.made);
         return NULL;
      }
   }
   *made = flat.made;
   return flat.to;
}

int xenos_shader_from_d3d9(const uint32_t *tokens, size_t token_count,
      xenos_shader_t *shader)
{
   uint32_t *flat = NULL;
   xs_context_t ctx;
   unsigned i, j, control, slots, exports, real;
   memset(shader, 0, sizeof(*shader));
   memset(&ctx, 0, sizeof(ctx));
   memset(ctx.temp_map, XS_NO_REGISTER, sizeof(ctx.temp_map));
   memset(ctx.input_map, XS_NO_REGISTER, sizeof(ctx.input_map));
   memset(ctx.texture_map, XS_NO_REGISTER, sizeof(ctx.texture_map));
   memset(ctx.output_map, XS_NO_REGISTER, sizeof(ctx.output_map));
   memset(ctx.attr_map, XS_NO_REGISTER, sizeof(ctx.attr_map));
   ctx.fog_map = XS_NO_REGISTER;
   memset(ctx.texcrd_map, XS_NO_REGISTER, sizeof(ctx.texcrd_map));
   memset(ctx.int_constant, XS_NO_REGISTER, sizeof(ctx.int_constant));
   ctx.shader = shader;
   if (!tokens || !token_count)
      xs_fail(&ctx, "no bytecode", 0);
   else if ((tokens[0] >> 16) == 0xFFFE)
      shader->is_vertex = 1;
   else if ((tokens[0] >> 16) != 0xFFFF)
      xs_fail(&ctx, "not a Direct3D 9 shader", tokens[0] >> 16);
   if (!ctx.failed)
   {
      ctx.major = (tokens[0] >> 8) & 0xFF;
      if (ctx.major < 2 || ctx.major > 3)
         xs_fail(&ctx, "only shader models 2 and 3 are translated",
               ctx.major);
   }
   if (!ctx.failed && (flat = xs_flatten(&ctx, tokens, token_count,
               &token_count)))
      tokens = flat;
   if (!ctx.failed)
      xs_survey(&ctx, tokens, token_count);
   if (!ctx.failed && shader->is_vertex)
      xs_vertex_fetches(&ctx);
   if (!ctx.failed)
      xs_translate(&ctx, tokens, token_count);
   free(flat);
   if (!ctx.failed && !ctx.real)
      xs_fail(&ctx, "the program does nothing", 0);
   if (!ctx.failed)
   {
      xs_forward(&ctx);
      xs_trim(&ctx);
      xs_write_out(&ctx);
      xs_widen(&ctx);
      xs_shorten(&ctx);
      xs_waits(&ctx);
      xs_hoist_allocs(&ctx);
   }
   if (!ctx.failed)
   {
      control                  = xs_schedule(&ctx, NULL, 0);
      slots                    = (control + 1) / 2;
      exports                  = 0;
      for (i = 0; i < ctx.count; i++)
         if (ctx.list[i].interpolator != XS_NO_REGISTER)
            exports++;
      shader->register_count   = ctx.highest + 1;
      /* The fetches come first here, whatever the position is made of */
      shader->position_after_fetch = shader->is_vertex
         && shader->input_count != 0;
      /* An empty instruction ends it, as the console compiler's do */
      shader->code_words       = (size_t)(slots + ctx.real + 1) * 3;
      shader->code             = (uint32_t*)calloc(shader->code_words,
            sizeof(uint32_t));
      shader->export_addresses = (unsigned short*)calloc(exports + 1,
            sizeof(unsigned short));
      if (!shader->code || !shader->export_addresses)
         xs_fail(&ctx, "out of memory", (unsigned)shader->code_words);
      else if (slots + ctx.real > 4096 || control > 4096)
         xs_fail(&ctx, "program too long to address", ctx.real);
      else
      {
         xs_schedule(&ctx, shader->code, slots);
         real = 0;
         for (i = 0; i < ctx.count; i++)
         {
            const xs_instruction_t *instruction = &ctx.list[i];
            uint32_t *words = &shader->code[(slots + real) * 3];
            if (instruction->marker)
               continue;
            real++;
            memcpy(words, instruction->words, sizeof(instruction->words));
            /* Run where the predicate is set */
            if (instruction->predicated && instruction->is_fetch)
            {
               words[1] |= (uint32_t)1 << 31;
               words[2] |= (uint32_t)1 << 31;
            }
            else if (instruction->predicated)
               words[1] |= (uint32_t)3 << 27;
         }
         for (i = 0; i < shader->input_count; i++)
            shader->inputs[i].fetch_address =
               (unsigned short)(shader->inputs[i].fetch_address + slots);
         exports = 0;
         for (j = 0; j < shader->output_count; j++)
         {
            xenos_shader_slot_t *slot = &shader->outputs[j];
            slot->export_first        = (unsigned short)exports;
            real                      = 0;
            for (i = 0; i < ctx.count; i++)
            {
               if (ctx.list[i].marker)
                  continue;
               if (ctx.list[i].interpolator == slot->slot_register)
                  shader->export_addresses[exports++] =
                     (unsigned short)(slots + real);
               real++;
            }
            slot->export_count        =
               (unsigned short)(exports - slot->export_first);
         }
      }
   }
   free(ctx.list);
   if (ctx.failed)
      xenos_shader_free(shader);
   return !ctx.failed;
}

void xenos_shader_free(xenos_shader_t *shader)
{
   if (shader)
   {
      free(shader->code);
      free(shader->export_addresses);
      shader->code             = NULL;
      shader->export_addresses = NULL;
      shader->code_words       = 0;
   }
}
