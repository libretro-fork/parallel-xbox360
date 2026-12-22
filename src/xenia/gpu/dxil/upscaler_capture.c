/* Direct DXIL of the upscaler capture pass. MSVC C89; BSD license. */
#include "upscaler_capture.h"
#include "guest_resources.h"
#include <dxil_module.h>
#include <dxil_function.h>

typedef struct Capture {
  XeDxilAlu alu;
  struct dxil_module *m;
} Capture;

static XeDxilValue keep(Capture *c, XeDxilValue value) {
  if (!value) c->alu.failed = 1;
  return value;
}
static XeDxilValue ic(Capture *c, int32_t value) {
  return keep(c, dxil_module_get_int32_const(c->m, value));
}
static XeDxilValue fc(Capture *c, float value) {
  return keep(c, dxil_module_get_float_const(c->m, value));
}
/* Integer or float by its operands: add, sub, mul, and SDIV as the float
 * division. */
static XeDxilValue bin(Capture *c, enum dxil_bin_opcode op, XeDxilValue a, XeDxilValue b) {
  return keep(c, a && b ? dxil_emit_binop(c->m, op, a, b, 0) : NULL);
}
static XeDxilValue cmp(Capture *c, enum dxil_cmp_pred pred, XeDxilValue a, XeDxilValue b) {
  return keep(c, a && b ? dxil_emit_cmp(c->m, pred, a, b) : NULL);
}
static XeDxilValue pick(Capture *c, XeDxilValue condition, XeDxilValue yes, XeDxilValue no) {
  return keep(c, condition && yes && no ? dxil_emit_select(c->m, condition, yes, no) : NULL);
}
static XeDxilValue to_float(Capture *c, XeDxilValue value) {
  return keep(c, value ? dxil_emit_cast(c->m, DXIL_CAST_SITOFP,
      dxil_module_get_float_type(c->m, 32), value) : NULL);
}
/* One 16-byte row of the constants, as four floats or four integers. */
static void row(Capture *c, XeDxilValue constants, unsigned index, int as_float, XeDxilValue out[4]) {
  const struct dxil_func *function = dxil_get_function(c->m, "dx.op.cbufferLoadLegacy",
      as_float ? DXIL_F32 : DXIL_I32);
  XeDxilValue args[3], loaded;
  unsigned i;
  args[0] = ic(c, 59); args[1] = constants; args[2] = ic(c, (int32_t)index);
  loaded = keep(c, function && args[0] && args[1] && args[2] ?
      dxil_emit_call(c->m, function, args, 3) : NULL);
  for (i = 0; i < 4; ++i)
    out[i] = keep(c, loaded ? dxil_emit_extractval(c->m, loaded, i) : NULL);
}
static int store(Capture *c, XeDxilValue image, XeDxilValue x, XeDxilValue y,
                 XeDxilValue r, XeDxilValue g) {
  const struct dxil_func *function = dxil_get_function(c->m, "dx.op.textureStore", DXIL_F32);
  XeDxilValue args[10];
  unsigned i;
  args[0] = ic(c, 67); args[1] = image; args[2] = x; args[3] = y;
  args[4] = dxil_module_get_undef(c->m, dxil_module_get_int_type(c->m, 32));
  args[5] = r; args[6] = g; args[7] = fc(c, 0.0f); args[8] = args[7];
  args[9] = dxil_module_get_int8_const(c->m, 15);
  for (i = 0; i < 10; ++i) if (!args[i]) return 0;
  return function && dxil_emit_call_void(c->m, function, args, 10);
}

int xe_dxil_build_upscaler_capture(int multisampled, XeDxilShaderBinary *binary) {
  XeDxilShaderModule *shader;
  Capture capture, *c = &capture;
  const struct dxil_func *function;
  XeDxilValue source, motion_image, depth_image, constants;
  XeDxilValue map[4][4], scale[4], motion_jitter[4], rect[4], last[4], last_float[4];
  XeDxilValue args[9], loaded, fill, inside, pixel[2], place[2], texel[2], then[4];
  XeDxilValue depth, motion[2], forward, value, zero, undefined;
  unsigned i, j, blocks;
  int result = 0;
  if (!binary) return 0;
  shader = xe_dxil_shader_create(DXIL_COMPUTE_SHADER);
  if (!shader) return 0;
  xe_dxil_alu_init(&c->alu, xe_dxil_shader_module(shader));
  c->m = c->alu.module;
  if (!xe_dxil_shader_threads(shader, 8, 8, 1) ||
      xe_dxil_shader_resource_typed(shader, XE_DXIL_RESOURCE_SRV,
        multisampled ? DXIL_RESOURCE_KIND_TEXTURE2DMS : DXIL_RESOURCE_KIND_TEXTURE2D,
        0, 0, 1, 0, DXIL_COMP_TYPE_F32) != 0 ||
      xe_dxil_shader_resource_typed(shader, XE_DXIL_RESOURCE_UAV, DXIL_RESOURCE_KIND_TEXTURE2D,
        0, 0, 1, 0, DXIL_COMP_TYPE_F32) != 0 ||
      xe_dxil_shader_resource_typed(shader, XE_DXIL_RESOURCE_UAV, DXIL_RESOURCE_KIND_TEXTURE2D,
        0, 1, 1, 0, DXIL_COMP_TYPE_F32) != 1 ||
      xe_dxil_shader_resource(shader, XE_DXIL_RESOURCE_CBV, DXIL_RESOURCE_KIND_CBUFFER,
        0, 0, 1, 128) != 0) goto done;
  source = xe_dxil_resource_handle(&c->alu, XE_DXIL_RESOURCE_SRV, 0, 0);
  motion_image = xe_dxil_resource_handle(&c->alu, XE_DXIL_RESOURCE_UAV, 0, 0);
  depth_image = xe_dxil_resource_handle(&c->alu, XE_DXIL_RESOURCE_UAV, 1, 1);
  constants = xe_dxil_resource_handle(&c->alu, XE_DXIL_RESOURCE_CBV, 0, 0);
  if (!source || !motion_image || !depth_image || !constants) goto done;
  for (i = 0; i < 4; ++i) row(c, constants, i, 1, map[i]); /* map[column][row] */
  row(c, constants, 4, 1, scale);          /* source_scale, source_offset */
  row(c, constants, 5, 1, motion_jitter);  /* motion_scale, jitter */
  row(c, constants, 6, 0, rect);
  row(c, constants, 7, 0, last);           /* source_max, flags, - */
  row(c, constants, 7, 1, last_float);     /* far_depth in .w */
  zero = ic(c, 0);
  undefined = dxil_module_get_undef(c->m, dxil_module_get_int_type(c->m, 32));
  fill = cmp(c, DXIL_ICMP_NE, bin(c, DXIL_BINOP_AND, last[2], ic(c, 1)), zero);
  function = dxil_get_function(c->m, "dx.op.threadId", DXIL_I32);
  inside = NULL;
  for (i = 0; i < 2; ++i) {
    args[0] = ic(c, 93); args[1] = ic(c, (int32_t)i);
    value = keep(c, function && args[0] && args[1] ? dxil_emit_call(c->m, function, args, 2) : NULL);
    pixel[i] = bin(c, DXIL_BINOP_ADD, value, pick(c, fill, zero, rect[i]));
    value = bin(c, DXIL_BINOP_AND, cmp(c, DXIL_ICMP_SGE, pixel[i], rect[i]),
        cmp(c, DXIL_ICMP_SLT, pixel[i], rect[2 + i]));
    inside = inside ? bin(c, DXIL_BINOP_AND, inside, value) : value;
    /* The pixel's centre on the render target, and the texel there. */
    value = bin(c, DXIL_BINOP_ADD, bin(c, DXIL_BINOP_MUL,
        bin(c, DXIL_BINOP_ADD, to_float(c, pixel[i]), fc(c, 0.5f)), scale[i]), scale[2 + i]);
    place[i] = bin(c, DXIL_BINOP_SUB, value, motion_jitter[2 + i]);
    function = dxil_get_function(c->m, "dx.op.unary", DXIL_F32);
    args[0] = ic(c, 27); args[1] = value;
    value = keep(c, function && args[0] && args[1] ? dxil_emit_call(c->m, function, args, 2) : NULL);
    value = keep(c, value ? dxil_emit_cast(c->m, DXIL_CAST_FPTOSI,
        dxil_module_get_int_type(c->m, 32), value) : NULL);
    value = pick(c, cmp(c, DXIL_ICMP_SLT, value, zero), zero, value);
    texel[i] = pick(c, cmp(c, DXIL_ICMP_SGT, value, last[i]), last[i], value);
    function = dxil_get_function(c->m, "dx.op.threadId", DXIL_I32);
  }
  if (c->alu.failed || !undefined) goto done;
  /* Nothing is written outside the rectangle unless the images are filled. */
  if (!dxil_function_reserve_blocks(c->m, 2, &blocks) ||
      !dxil_emit_branch(c->m, bin(c, DXIL_BINOP_OR, inside, fill), blocks, blocks + 1)) goto done;
  c->m->cur_emitting_func->basic_block_ids[blocks] = (int)c->m->cur_emitting_func->curr_block;
  function = dxil_get_function(c->m, "dx.op.textureLoad", DXIL_F32);
  args[0] = ic(c, 66); args[1] = source; args[2] = zero; /* mip 0, or sample 0 */
  args[3] = texel[0]; args[4] = texel[1]; args[5] = undefined;
  args[6] = multisampled ? undefined : zero; args[7] = args[6]; args[8] = undefined;
  loaded = keep(c, function && args[0] && args[3] && args[4] ?
      dxil_emit_call(c->m, function, args, 9) : NULL);
  depth = keep(c, loaded ? dxil_emit_extractval(c->m, loaded, 0) : NULL);
  /* then = map * (place, depth, 1) */
  for (j = 0; j < 4; ++j) {
    if (j == 2) continue;
    value = bin(c, DXIL_BINOP_MUL, map[0][j], place[0]);
    value = bin(c, DXIL_BINOP_ADD, value, bin(c, DXIL_BINOP_MUL, map[1][j], place[1]));
    value = bin(c, DXIL_BINOP_ADD, value, bin(c, DXIL_BINOP_MUL, map[2][j], depth));
    then[j] = bin(c, DXIL_BINOP_ADD, value, map[3][j]);
  }
  forward = cmp(c, DXIL_FCMP_OGT, then[3], fc(c, 0.0f));
  forward = bin(c, DXIL_BINOP_AND, forward, inside);
  for (i = 0; i < 2; ++i) {
    value = bin(c, DXIL_BINOP_SDIV, then[i], pick(c, forward, then[3], fc(c, 1.0f)));
    value = bin(c, DXIL_BINOP_MUL, bin(c, DXIL_BINOP_SUB, value, place[i]), motion_jitter[i]);
    motion[i] = pick(c, forward, value, fc(c, 0.0f));
  }
  depth = pick(c, inside, depth, last_float[3]);
  if (c->alu.failed ||
      !store(c, motion_image, pixel[0], pixel[1], motion[0], motion[1]) ||
      !store(c, depth_image, pixel[0], pixel[1], depth, fc(c, 0.0f)) ||
      !dxil_emit_branch(c->m, NULL, blocks + 1, 0)) goto done;
  c->m->cur_emitting_func->basic_block_ids[blocks + 1] = (int)c->m->cur_emitting_func->curr_block;
  if (!c->alu.failed && dxil_emit_ret_void(c->m)) result = xe_dxil_shader_finish(shader, binary);
done:
  xe_dxil_shader_destroy(shader);
  return result;
}
