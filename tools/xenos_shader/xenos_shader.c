/* Direct3D 9 token streams to Xenos microcode. C89.
 *
 * Straight-line programs only so far: no loops, branches, relative
 * addressing, derivatives or pixel kills; each of those is refused by
 * name rather than translated wrongly. */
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
   XS_D3D9_DEFB = 47, XS_D3D9_DEFI = 48,
   XS_D3D9_TEX = 66,
   XS_D3D9_DEF = 81,
   XS_D3D9_CMP = 88,
   XS_D3D9_DP2ADD = 90,
   XS_D3D9_COMMENT = 0xFFFE, XS_D3D9_END = 0xFFFF
};

/* D3DSHADER_PARAM_REGISTER_TYPE */
enum
{
   XS_D3D9_TEMP = 0, XS_D3D9_INPUT, XS_D3D9_CONST, XS_D3D9_TEXTURE,
   XS_D3D9_RASTOUT, XS_D3D9_ATTROUT, XS_D3D9_OUTPUT,
   XS_D3D9_COLOROUT = 8, XS_D3D9_DEPTHOUT = 9, XS_D3D9_SAMPLER = 10
};

/* Xenos ALU operations (xenia/gpu/ucode.h has what each does). */
enum
{
   XS_V_ADD = 0, XS_V_MUL = 1, XS_V_MAX = 2, XS_V_MIN = 3, XS_V_SGT = 5,
   XS_V_SGE = 6, XS_V_FRC = 8, XS_V_MAD = 11, XS_V_CNDGE = 13,
   XS_V_DP4 = 15, XS_V_DP3 = 16, XS_V_DP2ADD = 17
};
enum
{
   XS_S_EXP = 14, XS_S_LOG = 16, XS_S_RCP = 19, XS_S_RSQ = 22,
   XS_S_SIN = 48, XS_S_COS = 49, XS_S_RETAIN_PREV = 50
};

#define XS_EXPORT_POSITION 62
#define XS_EXPORT_DEPTH    61
#define XS_NO_REGISTER     0xFF
#define XS_MAX_REGISTERS   64
/* Operands copied out of constants, then a result */
#define XS_SCRATCH_COUNT   4

/* What an instruction needs allocated before it */
#define XS_ALLOC_POSITION  1
#define XS_ALLOC_PARAMS    2

typedef struct xs_operand
{
   unsigned char is_constant;
   unsigned char index;
   unsigned char swizzle[4];
   unsigned char negate;
   unsigned char absolute;
} xs_operand_t;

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
   uint32_t reads[2];        /* temporary registers read */
   unsigned char is_fetch;
   unsigned char alloc;
   unsigned char fetch_target;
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
   unsigned char temp_map[32];
   unsigned char input_map[16];
   unsigned char texture_map[8];
   unsigned char output_map[16];
   unsigned char attr_map[2];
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
   return made;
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
         absolute_constants |= operand->absolute;
      else
      {
         made->reads[index >> 5] |= (uint32_t)1 << (index & 31);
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
      unsigned needs = target->index == XS_EXPORT_POSITION
         ? XS_ALLOC_POSITION : XS_ALLOC_PARAMS;
      made->alloc    = (unsigned char)(needs & ~ctx->allocated);
      ctx->allocated |= needs;
   }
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
static xs_operand_t xs_source(xs_context_t *ctx, uint32_t token,
      unsigned slot)
{
   unsigned i;
   xs_operand_t operand;
   unsigned type     = ((token >> 28) & 7) | ((token >> 8) & 0x18);
   unsigned index    = token & 0x7FF;
   unsigned modifier = (token >> 24) & 0xF;
   memset(&operand, 0, sizeof(operand));
   for (i = 0; i < 4; i++)
      operand.swizzle[i] = (unsigned char)((token >> (16 + 2 * i)) & 3);
   if (token & (1u << 13))
      xs_fail(ctx, "relative addressing is not translated yet", index);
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
      case XS_D3D9_CONST:
         if (index > 255)
            xs_fail(ctx, "float constant out of range", index);
         operand.is_constant = 1;
         operand.index       = (unsigned char)index;
         break;
      default:
         xs_fail(ctx, "source register type is not translated", type);
   }
   if (operand.is_constant && operand.absolute)
   {
      xs_operand_t plain = operand;
      xs_target_t copy   = xs_register_target(ctx->scratch + slot, 0xF);
      plain.negate       = 0;
      for (i = 0; i < 4; i++)
         plain.swizzle[i] = (unsigned char)i;
      xs_vector(ctx, XS_V_MAX, &copy, &plain, &plain, NULL);
      operand.is_constant = 0;
      operand.absolute    = 0;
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
      xs_fail(ctx, "relative addressing is not translated yet", index);
   switch (type)
   {
      case XS_D3D9_TEMP:
         target.index = (unsigned char)xs_temp(ctx, index);
         return target;
      case XS_D3D9_RASTOUT:
         if (index == 0)
            found = XS_EXPORT_POSITION;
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
         found = XS_EXPORT_DEPTH;
         break;
      default:
         break;
   }
   if (found == XS_NO_REGISTER)
      xs_fail(ctx, "destination register is not translated",
            (type << 16) | index);
   if (found == XS_EXPORT_POSITION)
      ctx->shader->writes_position = 1;
   target.is_export = 1;
   target.index     = (unsigned char)found;
   return target;
}

static void xs_texture_fetch(xs_context_t *ctx, const xs_target_t *target,
      const xs_operand_t *coordinates, unsigned sampler)
{
   xs_instruction_t *made;
   xs_operand_t source = *coordinates;
   int direct          = !target->is_export && target->mask == 0xF
      && !target->saturate;
   unsigned into       = direct ? target->index : ctx->scratch + 3;
   if (sampler >= 32)
   {
      xs_fail(ctx, "sampler out of range", sampler);
      return;
   }
   /* A fetch reads a register as it is */
   if (source.is_constant || source.negate || source.absolute)
   {
      xs_target_t copy = xs_register_target(ctx->scratch, 0xF);
      xs_operand_t all = source;
      unsigned i;
      for (i = 0; i < 4; i++)
         all.swizzle[i] = (unsigned char)i;
      xs_vector(ctx, XS_V_MAX, &copy, &all, &all, NULL);
      source.is_constant = 0;
      source.negate      = 0;
      source.absolute    = 0;
      source.index       = (unsigned char)ctx->scratch;
   }
   made                = xs_append(ctx);
   made->is_fetch      = 1;
   made->fetch_target  = (unsigned char)into;
   made->reads[source.index >> 5] |= (uint32_t)1 << (source.index & 31);
   made->words[0]      = 1                      /* texture fetch */
      | ((uint32_t)source.index << 5)
      | ((uint32_t)into << 12)
      | (1u << 19)                              /* valid pixels only */
      | ((uint32_t)sampler << 20)
      | ((uint32_t)source.swizzle[0] << 26)
      | ((uint32_t)source.swizzle[1] << 28)
      | ((uint32_t)source.swizzle[2] << 30);
   /* xyzw as fetched; every filter as the sampler has it */
   made->words[1]      = 0x688 | (3u << 12) | (3u << 14) | (3u << 16)
      | (7u << 18) | (7u << 21) | (3u << 24) | (3u << 26)
      | ((uint32_t)(ctx->shader->is_vertex ? 0 : 1) << 28);
   made->words[2]      = (1u << 1) | (1u << 14); /* centre, 2D */
   ctx->shader->sampler_mask |= 1u << sampler;
   if (!direct)
   {
      xs_operand_t fetched = xs_temporary(into);
      xs_vector(ctx, XS_V_MAX, target, &fetched, &fetched, NULL);
   }
}

/* The fetches of a vertex shader's inputs, from r0.x's vertex: four
 * floats each from fetch constant 0, the first one whole and the rest
 * off its address. Direct3D rewrites them for the declaration bound. */
static void xs_vertex_fetches(xs_context_t *ctx)
{
   unsigned i;
   xenos_shader_t *shader = ctx->shader;
   for (i = 0; i < shader->input_count; i++)
   {
      xs_instruction_t *made         = xs_append(ctx);
      made->is_fetch                 = 1;
      made->fetch_target             = shader->inputs[i].slot_register;
      made->reads[0]                 = 1;
      made->words[0]                 =
           ((uint32_t)shader->inputs[i].slot_register << 12) | (1u << 19);
      made->words[1]                 = 0x688 | (38u << 16)
         | ((uint32_t)(i ? 1 : 0) << 30);
      made->words[2]                 = (shader->input_count * 4)
         | ((uint32_t)(i * 4) << 8);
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
         else if (shader->output_count < XENOS_SHADER_MAX_SLOTS)
         {
            slot                   = &shader->outputs[shader->output_count];
            slot->usage            = (unsigned char)usage;
            slot->usage_index      = (unsigned char)usage_index;
            slot->slot_register    = (unsigned char)shader->output_count++;
            ctx->output_map[index] = slot->slot_register;
         }
         break;
      case XS_D3D9_SAMPLER:
         if (((usage_token >> 27) & 0xF) != 2)
            xs_fail(ctx, "only 2D samplers are translated", index);
         break;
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
   unsigned kind, index;
   xenos_shader_t *shader = ctx->shader;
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
            written[0] |= 1u << (dest & 0x7FF);
         else if (type == XS_D3D9_ATTROUT && (dest & 0x7FF) < 2)
            written[1] |= 1u << (dest & 0x7FF);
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
            slot->slot_register = (unsigned char)shader->output_count++;
            if (kind)
               ctx->attr_map[index]   = slot->slot_register;
            else
               ctx->texcrd_map[index] = slot->slot_register;
         }
}

/* Declarations, constants and the registers everything gets. */
static void xs_survey(xs_context_t *ctx, const uint32_t *tokens,
      size_t token_count)
{
   size_t at              = 1;
   unsigned i;
   unsigned temps         = 0;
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
         at += 1 + ((token >> 16) & 0x7FFF);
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
         }
      }
      else if (opcode != XS_D3D9_DEFI && opcode != XS_D3D9_DEFB)
         for (i = 1; i <= length; i++)
         {
            uint32_t parameter = tokens[at + i];
            unsigned type      = ((parameter >> 28) & 7)
               | ((parameter >> 8) & 0x18);
            if (type == XS_D3D9_TEMP && (parameter & 0x7FF) < 32)
               temps |= 1u << (parameter & 0x7FF);
         }
      at += 1 + length;
   }
   if (shader->is_vertex && ctx->major < 3)
      xs_implicit_outputs(ctx, tokens, token_count);
   for (i = 0; i < 32; i++)
      if (temps & (1u << i))
         ctx->temp_map[i] = (unsigned char)next_register++;
   ctx->scratch           = next_register;
   shader->register_count = next_register + XS_SCRATCH_COUNT;
   if (shader->register_count > XS_MAX_REGISTERS)
      xs_fail(ctx, "more registers than a Xenos shader has",
            shader->register_count);
}

static void xs_translate(xs_context_t *ctx, const uint32_t *tokens,
      size_t token_count)
{
   size_t at = 1;
   while (at < token_count && !ctx->failed)
   {
      xs_target_t target, part, result;
      xs_operand_t a, b, c, held;
      uint32_t token   = tokens[at];
      unsigned opcode  = token & 0xFFFF;
      unsigned length  = (token >> 24) & 0xF;
      const uint32_t *p = &tokens[at + 1];
      if (opcode == XS_D3D9_END)
         break;
      if (opcode == XS_D3D9_COMMENT)
      {
         at += 1 + ((token >> 16) & 0x7FFF);
         continue;
      }
      at += 1 + length;
      if (     opcode == XS_D3D9_DCL || opcode == XS_D3D9_DEF
            || opcode == XS_D3D9_DEFI || opcode == XS_D3D9_DEFB
            || opcode == XS_D3D9_NOP)
         continue;
      if (token & (1u << 28))
      {
         xs_fail(ctx, "predicated instructions are not translated", opcode);
         break;
      }
      switch (opcode)
      {
         case XS_D3D9_MOV: case XS_D3D9_ADD: case XS_D3D9_SUB:
         case XS_D3D9_MAD: case XS_D3D9_MUL: case XS_D3D9_RCP:
         case XS_D3D9_RSQ: case XS_D3D9_DP3: case XS_D3D9_DP4:
         case XS_D3D9_MIN: case XS_D3D9_MAX: case XS_D3D9_SLT:
         case XS_D3D9_SGE: case XS_D3D9_EXP: case XS_D3D9_LOG:
         case XS_D3D9_LRP: case XS_D3D9_FRC: case XS_D3D9_POW:
         case XS_D3D9_ABS: case XS_D3D9_NRM: case XS_D3D9_SINCOS:
         case XS_D3D9_TEX: case XS_D3D9_CMP: case XS_D3D9_DP2ADD:
            break;
         default:
            xs_fail(ctx, "instruction is not translated", opcode);
      }
      if (ctx->failed || !length)
         break;
      target = xs_destination(ctx, p[0]);
      held   = xs_temporary(ctx->scratch + 3);
      result = xs_register_target(ctx->scratch + 3, 0xF);
      switch (opcode)
      {
         case XS_D3D9_MOV:
            a = xs_source(ctx, p[1], 0);
            xs_vector(ctx, XS_V_MAX, &target, &a, &a, NULL);
            break;
         case XS_D3D9_ABS:
            a = xs_source(ctx, p[1], 0);
            b = a;
            b.negate ^= 1;
            xs_vector(ctx, XS_V_MAX, &target, &a, &b, NULL);
            break;
         case XS_D3D9_FRC:
            a = xs_source(ctx, p[1], 0);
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
            a = xs_source(ctx, p[1], 0);
            b = xs_source(ctx, p[2], 1);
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
            a = xs_source(ctx, p[1], 0);
            b = xs_source(ctx, p[2], 1);
            c = xs_source(ctx, p[3], 2);
            xs_vector(ctx,
                    opcode == XS_D3D9_MAD ? XS_V_MAD
                  : opcode == XS_D3D9_CMP ? XS_V_CNDGE : XS_V_DP2ADD,
                  &target, &a, &b, &c);
            break;
         case XS_D3D9_LRP:
            /* s0 * (s1 - s2) + s2 */
            a = xs_source(ctx, p[1], 0);
            b = xs_source(ctx, p[2], 1);
            c = xs_source(ctx, p[3], 2);
            c.negate ^= 1;
            xs_vector(ctx, XS_V_ADD, &result, &b, &c, NULL);
            c.negate ^= 1;
            xs_vector(ctx, XS_V_MAD, &target, &a, &held, &c);
            break;
         case XS_D3D9_RCP:
         case XS_D3D9_RSQ:
         case XS_D3D9_EXP:
         case XS_D3D9_LOG:
            a = xs_source(ctx, p[1], 0);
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
            a = xs_source(ctx, p[1], 0);
            /* The source may be the destination: the sine first, into
             * a register of its own */
            part = xs_register_target(ctx->scratch + 3, 0xF);
            if (target.mask & 2)
               xs_scalar(ctx, XS_S_SIN, &part, &a);
            if (target.mask & 1)
            {
               part      = target;
               part.mask = 1;
               xs_scalar(ctx, XS_S_COS, &part, &a);
            }
            if (target.mask & 2)
            {
               part      = target;
               part.mask = 2;
               xs_vector(ctx, XS_V_MAX, &part, &held, &held, NULL);
            }
            break;
         case XS_D3D9_POW:
            /* 2 ^ (log2(|s0|) * s1) */
            a          = xs_source(ctx, p[1], 0);
            b          = xs_source(ctx, p[2], 1);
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
            a = xs_source(ctx, p[1], 0);
            xs_vector(ctx, XS_V_DP3, &result, &a, &a, NULL);
            xs_scalar(ctx, XS_S_RSQ, &result, &held);
            xs_vector(ctx, XS_V_MUL, &target, &a, &held, NULL);
            break;
         case XS_D3D9_TEX:
            if (length != 3 || ((token >> 16) & 0xFF))
            {
               xs_fail(ctx, "only a plain texld is translated",
                     (token >> 16) & 0xFF);
               break;
            }
            a = xs_source(ctx, p[1], 0);
            xs_texture_fetch(ctx, &target, &a, p[2] & 0x7FF);
            break;
         default:
            xs_fail(ctx, "instruction is not translated", opcode);
      }
   }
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

/* The control flow in front of the instructions: an exec for every six
 * of them, the last one ending the program, and an alloc before the
 * first write of each kind of output. With @code NULL, only counted. */
static unsigned xs_schedule(xs_context_t *ctx, uint32_t *code,
      unsigned first)
{
   unsigned at            = 0;
   unsigned made          = 0;
   uint32_t pending[2]    = { 0, 0 };
   xenos_shader_t *shader = ctx->shader;
   while (at < ctx->count)
   {
      unsigned count    = 0;
      uint32_t sequence = 0;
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
         unsigned size = shader->is_vertex && shader->output_count
            ? shader->output_count - 1 : 0;
         if (code)
            xs_control(code, made, size, 0xC000 | (2u << 9));
         made++;
      }
      while (     count < 6 && at + count < ctx->count
               && !(count && ctx->list[at + count].alloc))
      {
         xs_instruction_t *instruction = &ctx->list[at + count];
         if (instruction->is_fetch)
         {
            unsigned target = instruction->fetch_target;
            sequence       |= (uint32_t)1 << (2 * count);
            pending[target >> 5] |= (uint32_t)1 << (target & 31);
         }
         else if (   (instruction->reads[0] & pending[0])
                  || (instruction->reads[1] & pending[1]))
         {
            /* Reads what a fetch still in flight is to bring */
            sequence  |= (uint32_t)2 << (2 * count);
            pending[0] = 0;
            pending[1] = 0;
         }
         count++;
      }
      if (code)
         xs_control(code, made,
               (first + at) | ((uint32_t)count << 12) | (sequence << 16),
               (at + count == ctx->count ? 0x2000 : 0x1000) | (1u << 9));
      made++;
      at += count;
   }
   return made;
}

int xenos_shader_from_d3d9(const uint32_t *tokens, size_t token_count,
      xenos_shader_t *shader)
{
   xs_context_t ctx;
   unsigned i, control, slots;
   memset(shader, 0, sizeof(*shader));
   memset(&ctx, 0, sizeof(ctx));
   memset(ctx.temp_map, XS_NO_REGISTER, sizeof(ctx.temp_map));
   memset(ctx.input_map, XS_NO_REGISTER, sizeof(ctx.input_map));
   memset(ctx.texture_map, XS_NO_REGISTER, sizeof(ctx.texture_map));
   memset(ctx.output_map, XS_NO_REGISTER, sizeof(ctx.output_map));
   memset(ctx.attr_map, XS_NO_REGISTER, sizeof(ctx.attr_map));
   memset(ctx.texcrd_map, XS_NO_REGISTER, sizeof(ctx.texcrd_map));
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
   if (!ctx.failed)
      xs_survey(&ctx, tokens, token_count);
   if (!ctx.failed && shader->is_vertex)
      xs_vertex_fetches(&ctx);
   if (!ctx.failed)
      xs_translate(&ctx, tokens, token_count);
   if (!ctx.failed && !ctx.count)
      xs_fail(&ctx, "the program does nothing", 0);
   if (!ctx.failed)
   {
      control            = xs_schedule(&ctx, NULL, 0);
      slots              = (control + 1) / 2;
      shader->code_words = (size_t)(slots + ctx.count) * 3;
      shader->code       = (uint32_t*)calloc(shader->code_words,
            sizeof(uint32_t));
      if (!shader->code)
         xs_fail(&ctx, "out of memory", (unsigned)shader->code_words);
      else if (slots + ctx.count > 4096)
         xs_fail(&ctx, "program too long to address", ctx.count);
      else
      {
         xs_schedule(&ctx, shader->code, slots);
         for (i = 0; i < ctx.count; i++)
            memcpy(&shader->code[(slots + i) * 3], ctx.list[i].words,
                  sizeof(ctx.list[i].words));
         for (i = 0; i < shader->input_count; i++)
            shader->inputs[i].fetch_address =
               (unsigned short)(shader->inputs[i].fetch_address + slots);
      }
   }
   free(ctx.list);
   if (ctx.failed)
   {
      free(shader->code);
      shader->code       = NULL;
      shader->code_words = 0;
   }
   return !ctx.failed;
}

void xenos_shader_free(xenos_shader_t *shader)
{
   if (shader)
   {
      free(shader->code);
      shader->code       = NULL;
      shader->code_words = 0;
   }
}
