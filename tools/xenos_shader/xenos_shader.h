/* Direct3D 9 shader bytecode (shader model 2 and 3 token streams, as
 * fxc writes them for a PC) translated to Xenos microcode, and the
 * microcode put in the container an Xbox 360 loads a shader from. C89. */
#ifndef XENOS_SHADER_H
#define XENOS_SHADER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XENOS_SHADER_MAX_SLOTS    16
#define XENOS_SHADER_MAX_LITERALS 64
#define XENOS_SHADER_MAX_LOOPS    16

/* D3DDECLUSAGE */
enum xenos_shader_usage
{
   XENOS_SHADER_USAGE_POSITION = 0,
   XENOS_SHADER_USAGE_PSIZE    = 4,
   XENOS_SHADER_USAGE_TEXCOORD = 5,
   XENOS_SHADER_USAGE_COLOR    = 10,
   XENOS_SHADER_USAGE_FOG      = 11
};

/* A vertex input or an interpolator. */
typedef struct xenos_shader_slot
{
   unsigned char usage;       /* D3DDECLUSAGE */
   unsigned char usage_index;
   /* The register it is fetched or interpolated into; for a vertex
    * shader's output, the interpolator it is exported to. */
   unsigned char slot_register;
   unsigned char mask;        /* the components declared or written */
   /* A vertex input's fetch: its instruction's address in the microcode. */
   unsigned short fetch_address;
   /* A vertex shader's output: the instructions that export to it, as
    * export_count addresses from export_addresses[export_first]. */
   unsigned short export_first;
   unsigned short export_count;
} xenos_shader_slot_t;

/* A float constant the program defines itself (def). */
typedef struct xenos_shader_literal
{
   unsigned short constant_register;
   float value[4];
} xenos_shader_literal_t;

/* A loop's int constant, which the program defines itself: which of
 * the console's 32 (a vertex shader's are 0 to 15, a pixel shader's 16
 * to 31), and its count, start and step, a byte each from the lowest. */
typedef struct xenos_shader_loop
{
   unsigned char constant_register;
   uint32_t value;
} xenos_shader_loop_t;

typedef struct xenos_shader
{
   uint32_t *code;            /* host-endian words, three an instruction */
   size_t code_words;
   unsigned is_vertex;
   unsigned register_count;   /* r0 up to this are used */
   unsigned input_count;
   unsigned output_count;     /* a vertex shader's interpolators */
   unsigned literal_count;
   unsigned loop_count;
   uint32_t loops_used;       /* a bit for each int constant a loop reads */
   /* The bool constants its branches read, in the console's numbers
    * (a pixel shader's follow a vertex shader's 128), a bit for every
    * 64 of them */
   unsigned bools_used;
   unsigned kills;            /* a pixel shader that may discard */
   /* A pixel shader that reads its pixel's position: the register it
    * arrives in, and whether there is one */
   unsigned reads_pixel_position;
   unsigned pixel_position_register;
   unsigned sampler_mask;     /* texture fetch constants read */
   unsigned color_mask;       /* a pixel shader's colours written */
   unsigned writes_position;
   unsigned writes_point_size;
   unsigned writes_depth;
   /* A vertex shader whose position is exported after vertex fetches */
   unsigned position_after_fetch;
   unsigned short *export_addresses;
   xenos_shader_slot_t inputs[XENOS_SHADER_MAX_SLOTS];
   xenos_shader_slot_t outputs[XENOS_SHADER_MAX_SLOTS];
   xenos_shader_literal_t literals[XENOS_SHADER_MAX_LITERALS];
   xenos_shader_loop_t loops[XENOS_SHADER_MAX_LOOPS];
   char error[128];           /* why it could not be translated */
} xenos_shader_t;

/* Nonzero when translated; otherwise @shader->error says why not.
 * @shader->code is the caller's to free with xenos_shader_free(). */
int xenos_shader_from_d3d9(const uint32_t *tokens, size_t token_count,
      xenos_shader_t *shader);
void xenos_shader_free(xenos_shader_t *shader);

/* The container of a translated @shader: what the console's Direct3D
 * (or libxenon's Xe_LoadShaderFromMemory) is handed, big-endian. The
 * constant table is taken from @tokens, the bytecode @shader was
 * translated from. Nonzero when written, with *@container the caller's
 * to free(); otherwise @error says why not. */
int xenos_shader_container(const xenos_shader_t *shader,
      const uint32_t *tokens, size_t token_count,
      unsigned char **container, size_t *container_bytes, char error[128]);

#ifdef __cplusplus
}
#endif

#endif
