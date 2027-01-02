/* Guest texture fetch policies, without a shader-language intermediary.
 * MSVC C89; BSD license. Rules follow the owned Xenia texture translator. */
#include "guest_texture_stage.h"
#include "guest_resources.h"
#include "edram_format.h"
#include "../../../../libretro/core_texture_conversion.h"
#include <dxil_module.h>
#include <dxil_function.h>
#include <stdlib.h>
#include <string.h>
static unsigned computed_lod(const XeDxilTextureInstruction *i, unsigned pixel) { return i->computed_lod && (pixel || i->register_gradients); }
static unsigned aniso(const XeDxilTextureInstruction *i, unsigned pixel) {
  unsigned a = computed_lod(i,pixel) ? i->aniso_filter : 0;
  return a == 7 ? a : a > 5 ? 5 : a;
}
static int layout_valid(const XeDxilTextureLayout *l) {
  return l && l->texture_count <= XE_DXIL_TEXTURE_BINDINGS_MAX && l->sampler_count <= XE_DXIL_SAMPLER_BINDINGS_MAX;
}
int xe_dxil_texture_layout_texture(const XeDxilTextureLayout *l, unsigned fc, unsigned dimension, unsigned sign) {
  unsigned n;
  if (!layout_valid(l)) return -1;
  for (n = 0; n < l->texture_count; ++n) if (l->textures[n].fetch_constant == fc && l->textures[n].dimension == dimension && l->textures[n].is_signed == sign) return (int)n;
  return -1;
}
int xe_dxil_texture_layout_sampler(const XeDxilTextureLayout *l, const XeDxilTextureInstruction *i, unsigned pixel) {
  unsigned n, a;
  if (!layout_valid(l) || !i) return -1;
  a = aniso(i,pixel);
  for (n = 0; n < l->sampler_count; ++n) if (l->samplers[n].fetch_constant == i->constant_index &&
      l->samplers[n].mag_filter == i->mag_filter && l->samplers[n].min_filter == i->min_filter &&
      l->samplers[n].mip_filter == (i->opcode == 17 ? 1u : i->mip_filter) && l->samplers[n].aniso_filter == a) return (int)n;
  return -1;
}
int xe_dxil_texture_layout_add(XeDxilTextureLayout *l, const XeDxilTextureInstruction *i, unsigned pixel) {
  unsigned sign, dimension, first, last, needed = 0; XeDxilSamplerBinding *s; XeDxilTextureBinding *t; int sampler;
  if (!layout_valid(l) || !i || i->constant_index > 31) return 0;
  if (xe_dxil_texture_query_supported(i->opcode,pixel)) return 1;
  if (i->opcode == 17 && (!pixel || !i->computed_lod || i->register_gradients)) return 1;
  if ((i->opcode != 1 && i->opcode != 17) || i->dimension > 3 || i->mag_filter > 3 || i->min_filter > 3 || i->mip_filter > 3 || i->aniso_filter > 7) return 0;
  first = i->dimension == 3 ? 3 : 1; last = i->dimension == 2 ? 2 : first;
  for (dimension = first; dimension <= last; ++dimension) for (sign = 0; sign < 2; ++sign) if (xe_dxil_texture_layout_texture(l,i->constant_index,dimension,sign) < 0) ++needed;

  sampler = xe_dxil_texture_layout_sampler(l,i,pixel);
  if (needed > XE_DXIL_TEXTURE_BINDINGS_MAX-l->texture_count || (sampler < 0 && l->sampler_count == XE_DXIL_SAMPLER_BINDINGS_MAX)) return 0;
  for (dimension = first; dimension <= last; ++dimension) for (sign = 0; sign < 2; ++sign) if (xe_dxil_texture_layout_texture(l,i->constant_index,dimension,sign) < 0) {
    t = &l->textures[l->texture_count++]; t->fetch_constant = i->constant_index; t->dimension = dimension; t->is_signed = sign;
  }
  if (sampler < 0) { s = &l->samplers[l->sampler_count++]; s->fetch_constant = i->constant_index;
    s->mag_filter = i->mag_filter; s->min_filter = i->min_filter; s->mip_filter = i->opcode == 17 ? 1 : i->mip_filter; s->aniso_filter = aniso(i,pixel); }
  l->used_texture_mask |= 1u<<i->constant_index;
  if (i->opcode == 1) l->sampled_texture_mask |= 1u<<i->constant_index;
  return 1;
}
struct XeDxilTextureStage {
  XeDxilShaderModule *shader;
  XeDxilAlu alu;
  XeDxilTextureStageOptions options;
  XeDxilValue system, fetch, indices, resolved, signs[32], integer_bits[32], constants[32][4];
  /* Vectors of each xe_texture_conversion, but for that of the biased sign. */
  XeDxilValue conversion[32][3];
  unsigned texture_resource[4], sampler_resource, current_block;
};
typedef struct XeDxilTextureStage TextureStage;
static XeDxilValue ic(TextureStage *t, uint32_t v) { return dxil_module_get_int32_const(t->alu.module,(int32_t)v); }
static XeDxilValue fc(TextureStage *t, float v) { return dxil_module_get_float_const(t->alu.module,v); }
static XeDxilValue bin(TextureStage *t, enum dxil_bin_opcode op, XeDxilValue a, XeDxilValue b) {
  XeDxilValue v = a && b ? dxil_emit_binop(t->alu.module,op,a,b,0) : NULL; if (!v) t->alu.failed = 1; return v;
}
static XeDxilValue cmp(TextureStage *t, enum dxil_cmp_pred op, XeDxilValue a, XeDxilValue b) {
  XeDxilValue v = a && b ? dxil_emit_cmp(t->alu.module,op,a,b) : NULL; if (!v) t->alu.failed = 1; return v;
}
static XeDxilValue pick(TextureStage *t, XeDxilValue c, XeDxilValue a, XeDxilValue b) {
  XeDxilValue v = c && a && b ? dxil_emit_select(t->alu.module,c,a,b) : NULL; if (!v) t->alu.failed = 1; return v;
}
static XeDxilValue cast(TextureStage *t, enum dxil_cast_opcode op, unsigned floating, XeDxilValue v) {
  v = v ? dxil_emit_cast(t->alu.module,op,floating ? dxil_module_get_float_type(t->alu.module,32) : dxil_module_get_int_type(t->alu.module,32),v) : NULL;
  if (!v) t->alu.failed = 1;
  return v;
}
static XeDxilValue field(TextureStage *t, XeDxilValue v, unsigned shift, unsigned mask) { return bin(t,DXIL_BINOP_AND,bin(t,DXIL_BINOP_LSHR,v,ic(t,shift)),ic(t,mask)); }
static XeDxilValue signed_bits(TextureStage *t, XeDxilValue v, unsigned shift, unsigned width) {
  return bin(t,DXIL_BINOP_ASHR,bin(t,DXIL_BINOP_SHL,v,ic(t,32-shift-width)),ic(t,32-width));
}
static XeDxilValue unary(TextureStage *t, unsigned opcode, XeDxilValue v) {
  const struct dxil_func *function = dxil_get_function(t->alu.module,"dx.op.unary",DXIL_F32); XeDxilValue args[2];
  args[0] = ic(t,opcode); args[1] = v;
  v = function && v ? dxil_emit_call(t->alu.module,function,args,2) : NULL; if (!v) t->alu.failed = 1; return v;
}
static XeDxilValue maximum(TextureStage *t, XeDxilValue a, XeDxilValue b) {
  const struct dxil_func *function = dxil_get_function(t->alu.module,"dx.op.binary",DXIL_F32); XeDxilValue args[3], v;
  args[0] = ic(t,35); args[1] = a; args[2] = b;
  v = function && a && b ? dxil_emit_call(t->alu.module,function,args,3) : NULL; if (!v) t->alu.failed = 1; return v;
}
static void begin(TextureStage *t, unsigned block) { t->alu.module->cur_emitting_func->basic_block_ids[block] = (int)t->alu.module->cur_emitting_func->curr_block; t->current_block = block; }
/* All metadata loads dominate guest control flow. Reuse each 16-byte CBV
 * vector and extract a constant lane instead of emitting dynamic lane selects. */
static XeDxilValue cached_word(TextureStage *t, XeDxilValue handle, unsigned word,
    unsigned base_vector, XeDxilValue *vectors, unsigned count) {
  const struct dxil_func *function; XeDxilValue args[3], value; unsigned vector = word/4;
  if (vector < base_vector || vector-base_vector >= count) { t->alu.failed = 1; return NULL; }
  vector -= base_vector;
  if (!vectors[vector]) {
    function = dxil_get_function(t->alu.module,"dx.op.cbufferLoadLegacy",DXIL_I32);
    args[0] = ic(t,59); args[1] = handle; args[2] = ic(t,word/4);
    vectors[vector] = function ? dxil_emit_call(t->alu.module,function,args,3) : NULL;
  }
  value = vectors[vector] ? dxil_emit_extractval(t->alu.module,vectors[vector],word%4) : NULL;
  if (!value) t->alu.failed = 1;
  return value;
}
/* A float vector of the constants, for vector_lane. */
static XeDxilValue float_vector(TextureStage *t, unsigned word) {
  const struct dxil_func *function =
      dxil_get_function(t->alu.module, "dx.op.cbufferLoadLegacy", DXIL_F32);
  XeDxilValue args[3], v;
  args[0] = ic(t, 59);
  args[1] = t->system;
  args[2] = ic(t, word / 4);
  v = function ? dxil_emit_call(t->alu.module, function, args, 3) : NULL;
  if (!v) t->alu.failed = 1;
  return v;
}
static XeDxilValue vector_lane(TextureStage *t, XeDxilValue vector,
                               unsigned lane) {
  XeDxilValue v =
      vector ? dxil_emit_extractval(t->alu.module, vector, lane) : NULL;
  if (!v) t->alu.failed = 1;
  return v;
}
XeDxilTextureStage *xe_dxil_texture_stage_create(XeDxilShaderModule *shader, XeDxilValue system,
    XeDxilValue fetch, const XeDxilTextureStageOptions *o) {
  TextureStage *t; struct dxil_module *m; unsigned n, j, words, dimension, declared = 0, seen = 0; int resource;
  XeDxilValue fetch_vectors[48], sign_vectors[3], integer_vectors[9];
  if (!shader || !system || !fetch || !o || !layout_valid(o->layout) || !o->layout->texture_count || !o->layout->sampler_count || o->system_constants_bytes > 65536) return NULL;
  m = xe_dxil_shader_module(shader); if (!m || m->minor_version < 6 || !m->cur_emitting_func || m->cur_emitting_func->curr_block ||
      (o->pixel_shader ? m->shader_kind != DXIL_PIXEL_SHADER : (m->shader_kind != DXIL_VERTEX_SHADER && m->shader_kind != DXIL_DOMAIN_SHADER && m->shader_kind != DXIL_COMPUTE_SHADER))) return NULL;
  t = (TextureStage *)calloc(1,sizeof(*t)); if (!t) return NULL;
  memset((void *)fetch_vectors,0,sizeof(fetch_vectors)); memset((void *)sign_vectors,0,sizeof(sign_vectors)); memset((void *)integer_vectors,0,sizeof(integer_vectors));
  t->shader = shader; t->options = *o; t->system = system; t->fetch = fetch; xe_dxil_alu_init(&t->alu,m); words = o->system_constants_bytes/4;
  if (!t->options.texture_scale_x) t->options.texture_scale_x = 1;
  if (!t->options.texture_scale_y) t->options.texture_scale_y = 1;
  if (t->options.texture_scale_x > 16 || t->options.texture_scale_y > 16) goto fail;
  t->resolved = ic(t,0);
  if (o->scale_resolved_offsets && (t->options.texture_scale_x > 1 || t->options.texture_scale_y > 1)) {
    if (o->resolved_word >= words) goto fail;
    t->resolved = xe_dxil_cbuffer_word(&t->alu,system,ic(t,o->resolved_word));
    if (!t->resolved) goto fail;
  }
  resource = xe_dxil_shader_resource(shader,XE_DXIL_RESOURCE_SRV,DXIL_RESOURCE_KIND_RAW_BUFFER,0,o->pixel_shader ? 3 : 2,1,0);
  if (resource < 0) goto fail;
  t->indices = xe_dxil_resource_handle(&t->alu,XE_DXIL_RESOURCE_SRV,(unsigned)resource,o->pixel_shader ? 3 : 2);
  for (n = 0; n < o->layout->texture_count; ++n) {
    dimension = o->layout->textures[n].dimension;
    if (dimension < 1 || dimension > 3) goto fail;
    if (declared&(1u<<dimension)) continue;
    resource = xe_dxil_shader_resource(shader,XE_DXIL_RESOURCE_SRV,dimension == 3 ? DXIL_RESOURCE_KIND_TEXTURECUBE : dimension == 2 ? DXIL_RESOURCE_KIND_TEXTURE3D : DXIL_RESOURCE_KIND_TEXTURE2D_ARRAY,o->pixel_shader ? 3 : 2,dimension-1,1,0);
    if (resource < 0) goto fail;
    t->texture_resource[dimension] = (unsigned)resource; declared |= 1u<<dimension;
  }
  resource = xe_dxil_shader_resource(shader,XE_DXIL_RESOURCE_SAMPLER,DXIL_RESOURCE_KIND_SAMPLER,o->pixel_shader ? 3 : 2,0,1,0);
  if (resource < 0) goto fail;
  t->sampler_resource = (unsigned)resource;
  for (n = 0; n < o->layout->texture_count; ++n) {
    unsigned f = o->layout->textures[n].fetch_constant;
    if (f > 31 || (o->layout->textures[n].dimension < 1 || o->layout->textures[n].dimension > 3) || o->layout->textures[n].is_signed > 1 || o->signs_word >= words || f/4 >= words-o->signs_word || o->integer_scale_word >= words || f >= words-o->integer_scale_word) goto fail;
    if (o->conversion_word % 4 || o->conversion_word >= words ||
        f * 16 + 15 >= words - o->conversion_word)
      goto fail;
    if (seen&(1u<<f)) continue;
    seen |= 1u<<f;
    t->signs[f] = field(t,cached_word(t,system,o->signs_word+f/4,o->signs_word/4,sign_vectors,3),(f%4)*8,255);
    t->integer_bits[f] = cached_word(t,system,o->integer_scale_word+f,o->integer_scale_word/4,integer_vectors,9);
    for (j = 0; j < 3; ++j)
      t->conversion[f][j] =
          float_vector(t, o->conversion_word + f * 16 + j * 4);
    for (j = 0; j < 4; ++j) t->constants[f][j] = cached_word(t,fetch,f*6+2+j,0,fetch_vectors,48);
  }
  if (!t->indices || t->alu.failed) goto fail;
  return t;
 fail: free(t); return NULL;
}
void xe_dxil_texture_stage_destroy(XeDxilTextureStage *t) { free(t); }
static int sample_if(TextureStage *t, XeDxilValue condition, unsigned binding, unsigned sampler,
    const XeDxilTextureSample *source, XeDxilValue result[4]) {
  struct dxil_module *m = t->alu.module; XeDxilTextureSample sample = *source;
  XeDxilValue index, values[4], incoming[2]; struct dxil_instr *phi; unsigned blocks, before, predecessors[2], j;
  before = t->current_block;
  if (!condition || !dxil_function_reserve_blocks(m,2,&blocks) || !dxil_emit_branch(m,condition,blocks,blocks+1)) return 0;
  begin(t,blocks);
  index = xe_dxil_raw_buffer_load(&t->alu,t->indices,ic(t,binding*8));
  sample.texture = xe_dxil_shader_heap_handle(t->shader,XE_DXIL_RESOURCE_SRV,t->texture_resource[sample.dimension == XE_DXIL_SAMPLE_CUBE ? 3 : sample.dimension == XE_DXIL_SAMPLE_3D ? 2 : 1],index,0);
  index = xe_dxil_raw_buffer_load(&t->alu,t->indices,ic(t,(t->options.layout->texture_count+sampler)*8+4));
  sample.sampler = xe_dxil_shader_heap_handle(t->shader,XE_DXIL_RESOURCE_SAMPLER,t->sampler_resource,index,0);
  if (!xe_dxil_texture_sample(&t->alu,&sample,values) || !dxil_emit_branch(m,NULL,blocks+1,0)) return 0;
  begin(t,blocks+1); predecessors[0] = before; predecessors[1] = blocks;
  for (j = 0; j < 4; ++j) {
    incoming[0] = fc(t,0); incoming[1] = values[j]; phi = dxil_emit_phi(m,dxil_module_get_float_type(m,32));
    if (!phi || !dxil_phi_add_incoming(phi,incoming,predecessors,2)) return 0;
    result[j] = dxil_instr_get_return_value(phi);
  }
  return !t->alu.failed;
}
static XeDxilValue lod_if(TextureStage *t, XeDxilValue condition, unsigned binding,
    unsigned sampler, const XeDxilTextureSample *sample) {
  struct dxil_module *m = t->alu.module; const struct dxil_func *function;
  XeDxilValue index, args[7], value, incoming[2]; struct dxil_instr *phi;
  unsigned blocks, before = t->current_block, predecessors[2];
  if (!condition || !dxil_function_reserve_blocks(m,2,&blocks) || !dxil_emit_branch(m,condition,blocks,blocks+1)) return NULL;
  begin(t,blocks); index = xe_dxil_raw_buffer_load(&t->alu,t->indices,ic(t,binding*8));
  args[0] = ic(t,81);
  args[1] = xe_dxil_shader_heap_handle(t->shader,XE_DXIL_RESOURCE_SRV,t->texture_resource[sample->dimension == XE_DXIL_SAMPLE_CUBE ? 3 : sample->dimension == XE_DXIL_SAMPLE_3D ? 2 : 1],index,0);
  index = xe_dxil_raw_buffer_load(&t->alu,t->indices,ic(t,(t->options.layout->texture_count+sampler)*8+4));
  args[2] = xe_dxil_shader_heap_handle(t->shader,XE_DXIL_RESOURCE_SAMPLER,t->sampler_resource,index,0);
  args[3] = sample->coordinates[0]; args[4] = sample->coordinates[1];
  args[5] = sample->dimension == XE_DXIL_SAMPLE_2D_ARRAY ? dxil_module_get_undef(m,dxil_module_get_float_type(m,32)) : sample->coordinates[2];
  args[6] = dxil_module_get_int1_const(m,0); function = dxil_get_function(m,"dx.op.calculateLOD",DXIL_F32);
  value = function && args[1] && args[2] ? dxil_emit_call(m,function,args,7) : NULL;
  if (!value || !dxil_emit_branch(m,NULL,blocks+1,0)) return NULL;
  begin(t,blocks+1); incoming[0] = fc(t,0); incoming[1] = value; predecessors[0] = before; predecessors[1] = blocks;
  phi = dxil_emit_phi(m,dxil_module_get_float_type(m,32));
  return phi && dxil_phi_add_incoming(phi,incoming,predecessors,2) ? dxil_instr_get_return_value(phi) : NULL;
}
/* The runtime dimensionality is uniform. Unselected views and a zero-weight
 * second array layer never issue a resource sample. */
static int volume_samples(TextureStage *t, const XeDxilTextureInstruction *i,
    const XeDxilTextureSample *source, XeDxilValue is_3d, XeDxilValue depth,
    unsigned sampler, const int bindings[4], XeDxilValue needed[2], XeDxilValue values[2][4]) {
  XeDxilTextureSample sample = *source;
  XeDxilValue volume[4], first[4], second[4], condition, stack, linear, mag, min, layer, fraction, next, gradient, filtered;
  unsigned sign, j;
  stack = cmp(t,DXIL_ICMP_EQ,is_3d,dxil_module_get_int1_const(t->alu.module,0));
  mag = i->volume_mag_filter == 3 ? cmp(t,DXIL_ICMP_NE,field(t,t->constants[i->constant_index][2],0,1),ic(t,0)) : dxil_module_get_int1_const(t->alu.module,i->volume_mag_filter == 1);
  min = i->volume_min_filter == 3 ? cmp(t,DXIL_ICMP_NE,field(t,t->constants[i->constant_index][2],1,1),ic(t,0)) : dxil_module_get_int1_const(t->alu.module,i->volume_min_filter == 1);
  linear = mag;
  if (sample.mode == XE_DXIL_SAMPLE_GRAD) {
    gradient = bin(t,DXIL_BINOP_MUL,maximum(t,unary(t,6,sample.ddx[2]),unary(t,6,sample.ddy[2])),depth);
    linear = pick(t,cmp(t,DXIL_FCMP_OGT,gradient,fc(t,1)),min,mag);
  }
  layer = bin(t,DXIL_BINOP_SUB,source->coordinates[2],pick(t,linear,fc(t,.5f),fc(t,0)));
  next = unary(t,27,layer); fraction = bin(t,DXIL_BINOP_SUB,layer,next);
  condition = bin(t,DXIL_BINOP_AND,linear,cmp(t,DXIL_FCMP_OGT,fraction,fc(t,0)));
  for (sign = 0; sign < 2; ++sign) {
    sample = *source; sample.dimension = XE_DXIL_SAMPLE_3D;
    if (!sample_if(t,bin(t,DXIL_BINOP_AND,needed[sign],is_3d),(unsigned)bindings[2+sign],sampler,&sample,volume)) return 0;
    sample.dimension = XE_DXIL_SAMPLE_2D_ARRAY; sample.coordinates[2] = next;
    if (!sample_if(t,bin(t,DXIL_BINOP_AND,needed[sign],stack),(unsigned)bindings[sign],sampler,&sample,first)) return 0;
    sample.coordinates[2] = bin(t,DXIL_BINOP_ADD,next,fc(t,1));
    if (!sample_if(t,bin(t,DXIL_BINOP_AND,bin(t,DXIL_BINOP_AND,needed[sign],stack),condition),(unsigned)bindings[sign],sampler,&sample,second)) return 0;
    for (j = 0; j < 4; ++j) {
      filtered = bin(t,DXIL_BINOP_ADD,first[j],bin(t,DXIL_BINOP_MUL,bin(t,DXIL_BINOP_SUB,second[j],first[j]),fraction));
      values[sign][j] = pick(t,is_3d,volume[j],pick(t,condition,filtered,first[j]));
    }
  }
  return !t->alu.failed;
}
static unsigned point_allowed(const XeDxilTextureInstruction *i, unsigned pixel) {
  return i->mag_filter != 1 && i->min_filter != 1 && i->mip_filter != 1 &&
    (!computed_lod(i,pixel) || i->aniso_filter == 0 || i->aniso_filter == 7);
}
static void cube_coordinates(TextureStage *t, XeDxilTextureSample *sample, XeDxilValue face, int offset) {
  XeDxilValue s, v, ns, nv, axis, negative, sign, x, y, z;
  s = bin(t,DXIL_BINOP_ADD,bin(t,DXIL_BINOP_MUL,sample->coordinates[0],fc(t,2)),fc(t,-3));
  v = bin(t,DXIL_BINOP_ADD,bin(t,DXIL_BINOP_MUL,sample->coordinates[1],fc(t,2)),fc(t,-3));
  face = maximum(t,bin(t,DXIL_BINOP_ADD,face,fc(t,(float)offset*.5f)),fc(t,0));
  face = pick(t,cmp(t,DXIL_FCMP_OLT,face,fc(t,5)),face,fc(t,5));
  face = cast(t,DXIL_CAST_FPTOUI,0,face);
  axis = bin(t,DXIL_BINOP_LSHR,face,ic(t,1)); negative = cmp(t,DXIL_ICMP_NE,bin(t,DXIL_BINOP_AND,face,ic(t,1)),ic(t,0));
  sign = pick(t,negative,fc(t,-1),fc(t,1)); ns = bin(t,DXIL_BINOP_SUB,fc(t,0),s); nv = bin(t,DXIL_BINOP_SUB,fc(t,0),v);
  x = pick(t,cmp(t,DXIL_ICMP_EQ,axis,ic(t,0)),sign,pick(t,cmp(t,DXIL_ICMP_EQ,axis,ic(t,1)),s,pick(t,negative,ns,s)));
  y = pick(t,cmp(t,DXIL_ICMP_EQ,axis,ic(t,1)),sign,nv);
  z = pick(t,cmp(t,DXIL_ICMP_EQ,axis,ic(t,0)),pick(t,negative,s,ns),pick(t,cmp(t,DXIL_ICMP_EQ,axis,ic(t,1)),pick(t,negative,nv,v),sign));
  sample->coordinates[0] = x; sample->coordinates[1] = y; sample->coordinates[2] = z;
}
/* Samples of both bindings to what the signs of the components say. Most
 * textures are all unsigned, and for those this is a branch not taken. */
static int decode_signs(TextureStage *t, unsigned f, unsigned used,
                        XeDxilValue any, const XeDxilValue unsigned_values[4],
                        const XeDxilValue signed_values[4],
                        XeDxilValue result[4]) {
  struct dxil_module *m = t->alu.module;
  XeDxilValue decoded[4], incoming[2], halves, half, h, v, sign, biased, twice;
  unsigned blocks, predecessors[2], j;
  struct dxil_instr *phi;
  predecessors[0] = t->current_block;
  if (!dxil_function_reserve_blocks(m, 2, &blocks) ||
      !dxil_emit_branch(m, any, blocks, blocks + 1))
    return 0;
  begin(t,blocks);
  halves = float_vector(t, t->options.conversion_word + f * 16 + 12);
  for (j = 0; j < 4; ++j) {
    if (!(used & (1u << j))) continue;
    /* See xe_texture_conversion for the half. */
    sign = bin(t, DXIL_BINOP_AND, t->signs[f], ic(t, 3u << (j * 2)));
    v = pick(t, cmp(t, DXIL_ICMP_EQ, sign, ic(t, 1u << (j * 2))),
             signed_values[j], unsigned_values[j]);
    half = vector_lane(t, halves, j);
    h = unary(t, 6, half);
    twice =
        bin(t, DXIL_BINOP_SUB, bin(t, DXIL_BINOP_MUL, v, fc(t, 2)), fc(t, 1));
    biased = bin(t, DXIL_BINOP_SDIV,
                 bin(t, DXIL_BINOP_SUB,
                     bin(t, DXIL_BINOP_MUL, v,
                         bin(t, DXIL_BINOP_SUB,
                             bin(t, DXIL_BINOP_MUL, h, fc(t, 2)), fc(t, 1))),
                     h),
                 bin(t, DXIL_BINOP_SUB, h, fc(t, 1)));
    biased = pick(t, cmp(t, DXIL_FCMP_OEQ, h, fc(t, 1)), twice, biased);
    biased = pick(t, cmp(t, DXIL_FCMP_OLT, half, fc(t, 0)),
                  maximum(t, biased, fc(t, -1)), biased);
    biased = pick(t, cmp(t, DXIL_FCMP_OEQ, half, fc(t, 0)),
                  bin(t, DXIL_BINOP_SUB, v, fc(t, 1)), biased);
    decoded[j] = pick(
        t, cmp(t, DXIL_ICMP_EQ, sign, ic(t, 3u << (j * 2))),
        xe_dxil_gamma_decode(&t->alu, xe_dxil_alu_saturate(&t->alu, v)),
        pick(t, cmp(t, DXIL_ICMP_EQ, sign, ic(t, 2u << (j * 2))), biased, v));
  }
  predecessors[1] = blocks;
  if (t->alu.failed || !dxil_emit_branch(m, NULL, blocks + 1, 0)) return 0;
  begin(t,blocks+1);
  for (j = 0; j < 4; ++j) {
    if (!(used & (1u << j))) continue;
    incoming[0] = unsigned_values[j];
    incoming[1] = decoded[j];
    phi = dxil_emit_phi(m, dxil_module_get_float_type(m, 32));
    if (!phi || !dxil_phi_add_incoming(phi, incoming, predecessors, 2))
      return 0;
    result[j] = dxil_instr_get_return_value(phi);
  }
  return 1;
}
/* abs(result)*(result < 0 ? roundEven(x*scale) : x*scale), for what the format
 * and the exponent need. Those are for the filter of the fetch constant: with
 * one of the instruction's own only normalized components are rounded, and all
 * to 16 fraction bits. */
static void apply_scale(TextureStage *t, unsigned f, unsigned used,
                        unsigned point, XeDxilValue values[4]) {
  XeDxilValue normalized = NULL, exponent = NULL, scale, factor, round, v;
  unsigned j;
  if (!point) {
    normalized = cmp(
        t, DXIL_ICMP_NE,
        bin(t, DXIL_BINOP_AND, t->integer_bits[f], ic(t, 1u << 24)), ic(t, 0));
    exponent =
        bin(t, DXIL_BINOP_SHL,
            bin(t, DXIL_BINOP_ADD, signed_bits(t, t->constants[f][1], 13, 6),
                ic(t, 127 - 16)),
            ic(t, 23));
    exponent = cast(t, DXIL_CAST_BITCAST, 1, exponent);
  }
  for (j = 0; j < 4; ++j) {
    if (!(used & (1u << j))) continue;
    scale = vector_lane(t, t->conversion[f][0], j);
    factor = vector_lane(t, t->conversion[f][1], j);
    round = cmp(t, DXIL_FCMP_OLT, factor, fc(t, 0));
    factor = unary(t, 6, factor);
    if (!point) {
      round = bin(t, DXIL_BINOP_AND, round, normalized);
      scale = pick(t, round, fc(t, 65536), scale);
      factor = pick(t, round, exponent, factor);
    }
    v = bin(t, DXIL_BINOP_MUL, values[j], scale);
    values[j] =
        bin(t, DXIL_BINOP_MUL, pick(t, round, unary(t, 26, v), v), factor);
  }
}
int xe_dxil_texture_stage_fetch(XeDxilTextureStage *stage, XeDxilAlu *alu, XeDxilAluIo *io,
    const XeDxilTextureInstruction *i, const XeDxilTextureOperands *op, XeDxilValue result[4]) {
  TextureStage *t = stage;
  XeDxilTextureSample sample;
  XeDxilTextureInstruction query;
  XeDxilValue sizes[3], texture_scale[2], snapped, center, first_texel,
      coordinates[2], grad_coordinates[3], is_3d, needed[2], volumes[2][4],
      original_width, actual_1d, wide, rows, linear_x, row, lod, scale, shift,
      value, snap, any, any_signed, any_unsigned, unsigned_values[4],
      signed_values[4];
  float epsilon;
  unsigned f, j, k, point, computed, components;
  int texture[4], sampler;
  if (!t || !alu || alu->module != t->alu.module || !io || !io->current_block || !i || !op || !result) return 0;
  if (i->opcode == 16 || (i->opcode == 17 && (!t->options.pixel_shader || !i->computed_lod || i->register_gradients))) { for (j = 0; j < 4; ++j) result[j] = fc(t,0); return !t->alu.failed; }
  if (i->opcode == 19) return xe_dxil_texture_weights(alu,i,op,t->fetch,result);
  if ((i->opcode != 1 && i->opcode != 17) || i->dimension > 3 || i->constant_index > 31 || !op->coordinate_count || (i->dimension && op->coordinate_count < (i->dimension >= 2 ? 3u : 2u))) return 0;
  if (i->opcode == 17) { query = *i; memset(query.offset_halves,0,sizeof(query.offset_halves)); i = &query; }
  f = i->constant_index; if (!t->signs[f] || !t->integer_bits[f]) return 0;
  for (j = 0; j < 2; ++j) { texture[j] = xe_dxil_texture_layout_texture(t->options.layout,f,i->dimension == 3 ? 3 : 1,j); if (texture[j] < 0) return 0; }
  if (i->dimension == 2) for (j = 0; j < 2; ++j) { texture[2+j] = xe_dxil_texture_layout_texture(t->options.layout,f,2,j); if (texture[2+j] < 0) return 0; }
  sampler = xe_dxil_texture_layout_sampler(t->options.layout,i,t->options.pixel_shader); if (sampler < 0) return 0;
  t->current_block = *io->current_block; point = point_allowed(i,t->options.pixel_shader); epsilon = i->opcode == 17 ? 0.0f : 1.5f/1024; computed = computed_lod(i,t->options.pixel_shader);
  memset(&sample,0,sizeof(sample)); sample.dimension = XE_DXIL_SAMPLE_2D_ARRAY; sample.mode = computed ? XE_DXIL_SAMPLE_GRAD : XE_DXIL_SAMPLE_LEVEL;
  components = i->dimension >= 2 ? 3 : !i->dimension && op->coordinate_count == 1 ? 1 : 2;
  actual_1d = original_width = NULL; wide = dxil_module_get_int1_const(t->alu.module,0);
  if (!i->dimension) {
    actual_1d = cmp(t,DXIL_ICMP_EQ,field(t,t->constants[f][3],9,3),ic(t,0));
    original_width = bin(t,DXIL_BINOP_ADD,field(t,t->constants[f][0],0,16777215),ic(t,1));
  }
  is_3d = i->dimension == 2 ? cmp(t,DXIL_ICMP_EQ,field(t,t->constants[f][3],9,3),ic(t,2)) : NULL;
  snap = i->opcode == 1 && i->dimension == 1 && !i->unnormalized && point ? cmp(t,DXIL_ICMP_NE,field(t,t->integer_bits[f],26,1),ic(t,0)) : dxil_module_get_int1_const(t->alu.module,0);
  for (j = 0; j < 2; ++j) {
    sizes[j] = bin(t,DXIL_BINOP_ADD,field(t,t->constants[f][0],j*13,8191),ic(t,1));
    if (i->dimension == 2) sizes[j] = pick(t,is_3d,bin(t,DXIL_BINOP_ADD,field(t,t->constants[f][0],j*11,2047),ic(t,1)),sizes[j]);
    if (!i->dimension) sizes[j] = components == 1 ? (j ? ic(t,1) : original_width) : pick(t,actual_1d,j ? ic(t,1) : original_width,sizes[j]);
    if (i->opcode == 1 && i->unnormalized && i->dimension == 1) {
      shift = field(t,t->constants[f][2],2,15); value = bin(t,DXIL_BINOP_LSHR,sizes[j],shift);
      value = pick(t,cmp(t,DXIL_ICMP_NE,value,ic(t,0)),value,ic(t,1));
      sizes[j] = pick(t,cmp(t,DXIL_ICMP_EQ,shift,field(t,t->constants[f][2],6,15)),value,sizes[j]);
    }
    sizes[j] = cast(t,DXIL_CAST_UITOFP,1,sizes[j]);
    texture_scale[j] = fc(t,1); value = j < components ? op->coordinates[j] : fc(t,0);
    if (t->options.scale_resolved_offsets && (j ? t->options.texture_scale_y : t->options.texture_scale_x) > 1) {
      texture_scale[j] = pick(t,cmp(t,DXIL_ICMP_NE,bin(t,DXIL_BINOP_AND,t->resolved,ic(t,1u<<f)),ic(t,0)),fc(t,(float)(j ? t->options.texture_scale_y : t->options.texture_scale_x)),fc(t,1));
      sizes[j] = bin(t,DXIL_BINOP_MUL,sizes[j],texture_scale[j]);
      if (i->unnormalized) value = bin(t,DXIL_BINOP_MUL,value,texture_scale[j]);
    }
    if (i->unnormalized) coordinates[j] = bin(t,DXIL_BINOP_SDIV,bin(t,DXIL_BINOP_ADD,value,fc(t,(float)i->offset_halves[j]*.5f)),sizes[j]);
    else coordinates[j] = bin(t,DXIL_BINOP_ADD,value,bin(t,DXIL_BINOP_SDIV,fc(t,(float)i->offset_halves[j]*.5f),sizes[j]));
    grad_coordinates[j] = !i->unnormalized && point ? coordinates[j] : bin(t,DXIL_BINOP_ADD,coordinates[j],bin(t,DXIL_BINOP_SDIV,fc(t,epsilon),sizes[j]));
    snapped = unary(t,27,bin(t,DXIL_BINOP_MUL,coordinates[j],sizes[j]));
    if (i->opcode == 1 && i->dimension == 1 && op->guest_center_valid && op->guest_center_delta[j]) {
      center = bin(t,DXIL_BINOP_MUL,bin(t,DXIL_BINOP_ADD,coordinates[j],op->guest_center_delta[j]),sizes[j]);
      if (i->offset_halves[j]) center = bin(t,DXIL_BINOP_ADD,center,bin(t,DXIL_BINOP_MUL,fc(t,(float)i->offset_halves[j]*.5f),bin(t,DXIL_BINOP_SUB,texture_scale[j],fc(t,1))));
      first_texel = bin(t,DXIL_BINOP_MUL,unary(t,27,bin(t,DXIL_BINOP_SDIV,unary(t,27,center),texture_scale[j])),texture_scale[j]);
      center = maximum(t,snapped,first_texel); value = bin(t,DXIL_BINOP_ADD,first_texel,bin(t,DXIL_BINOP_SUB,texture_scale[j],fc(t,1)));
      center = pick(t,cmp(t,DXIL_FCMP_OLT,center,value),center,value);
      snapped = pick(t,op->guest_center_valid,center,snapped);
    }
    sample.coordinates[j] = pick(t,snap,
      bin(t,DXIL_BINOP_SDIV,bin(t,DXIL_BINOP_ADD,snapped,fc(t,.5f)),sizes[j]),
      bin(t,DXIL_BINOP_ADD,coordinates[j],bin(t,DXIL_BINOP_SDIV,fc(t,epsilon),sizes[j])));
  }
  if (components == 1) { sample.coordinates[1] = coordinates[1] = grad_coordinates[1] = fc(t,0); }
  if (!i->dimension) {
    wide = bin(t,DXIL_BINOP_AND,actual_1d,cmp(t,DXIL_ICMP_UGT,original_width,ic(t,8192)));
    original_width = cast(t,DXIL_CAST_UITOFP,1,original_width);
    rows = unary(t,28,bin(t,DXIL_BINOP_SDIV,original_width,fc(t,8192)));
    rows = pick(t,cmp(t,DXIL_FCMP_OLT,rows,fc(t,64)),rows,fc(t,64));
    linear_x = bin(t,DXIL_BINOP_MUL,sample.coordinates[0],original_width);
    row = unary(t,27,bin(t,DXIL_BINOP_SDIV,linear_x,fc(t,8192)));
    value = bin(t,DXIL_BINOP_SDIV,bin(t,DXIL_BINOP_SUB,linear_x,bin(t,DXIL_BINOP_MUL,row,fc(t,8192))),fc(t,8192));
    sample.coordinates[0] = pick(t,wide,value,sample.coordinates[0]);
    value = bin(t,DXIL_BINOP_SDIV,bin(t,DXIL_BINOP_ADD,row,fc(t,.5f)),rows);
    sample.coordinates[1] = pick(t,wide,value,sample.coordinates[1]);
    if (components == 1 || (computed && !i->register_gradients)) { grad_coordinates[0] = sample.coordinates[0]; grad_coordinates[1] = sample.coordinates[1]; }
  }
  sample.coordinates[2] = fc(t,0);
  if (i->dimension == 2) {
    sizes[2] = cast(t,DXIL_CAST_UITOFP,1,bin(t,DXIL_BINOP_ADD,pick(t,is_3d,field(t,t->constants[f][0],22,1023),field(t,t->constants[f][0],26,63)),ic(t,1)));
    value = fc(t,(float)i->offset_halves[2]*.5f+epsilon);
    if (i->unnormalized) {
      shift = bin(t,DXIL_BINOP_ADD,op->coordinates[2],value);
      sample.coordinates[2] = pick(t,is_3d,bin(t,DXIL_BINOP_SDIV,shift,sizes[2]),shift);
    } else {
      shift = bin(t,DXIL_BINOP_ADD,bin(t,DXIL_BINOP_MUL,op->coordinates[2],sizes[2]),value);
      sample.coordinates[2] = pick(t,is_3d,bin(t,DXIL_BINOP_ADD,op->coordinates[2],bin(t,DXIL_BINOP_SDIV,value,sizes[2])),shift);
    }
    value = maximum(t,sample.coordinates[2],fc(t,0));
    value = pick(t,cmp(t,DXIL_FCMP_OLT,value,sizes[2]),value,sizes[2]);
    sample.coordinates[2] = pick(t,is_3d,sample.coordinates[2],value);
    grad_coordinates[2] = sample.coordinates[2];
  }
  if (i->dimension == 3) { sample.dimension = XE_DXIL_SAMPLE_CUBE; cube_coordinates(t,&sample,op->coordinates[2],i->offset_halves[2]); }
  if (i->opcode == 17) {
    XeDxilValue signed_query, unsigned_query, signed_condition, unsigned_condition, a, b;
    signed_condition = cmp(t,DXIL_ICMP_EQ,t->signs[f],ic(t,0x55));
    unsigned_condition = cmp(t,DXIL_ICMP_EQ,signed_condition,dxil_module_get_int1_const(t->alu.module,0));
    if (i->dimension == 2) {
      sample.dimension = XE_DXIL_SAMPLE_3D;
      a = lod_if(t,bin(t,DXIL_BINOP_AND,signed_condition,is_3d),(unsigned)texture[3],(unsigned)sampler,&sample);
      b = lod_if(t,bin(t,DXIL_BINOP_AND,unsigned_condition,is_3d),(unsigned)texture[2],(unsigned)sampler,&sample);
      value = cmp(t,DXIL_ICMP_EQ,is_3d,dxil_module_get_int1_const(t->alu.module,0)); sample.dimension = XE_DXIL_SAMPLE_2D_ARRAY;
      signed_query = lod_if(t,bin(t,DXIL_BINOP_AND,signed_condition,value),(unsigned)texture[1],(unsigned)sampler,&sample);
      unsigned_query = lod_if(t,bin(t,DXIL_BINOP_AND,unsigned_condition,value),(unsigned)texture[0],(unsigned)sampler,&sample);
      signed_query = pick(t,is_3d,a,signed_query); unsigned_query = pick(t,is_3d,b,unsigned_query);
    } else {
      signed_query = lod_if(t,signed_condition,(unsigned)texture[1],(unsigned)sampler,&sample);
      unsigned_query = lod_if(t,unsigned_condition,(unsigned)texture[0],(unsigned)sampler,&sample);
    }
    result[0] = pick(t,signed_condition,signed_query,unsigned_query);
    for (j = 1; j < 4; ++j) result[j] = fc(t,0);
    *io->current_block = t->current_block; return result[0] && !t->alu.failed;
  }
  if (computed && !(i->dimension >= 2 && !i->register_gradients)) {
    for (k = 0; k < 2; ++k) {
      scale = vector_lane(t, t->conversion[f][2], k);
      if (i->lod_bias_sixteenths)
        scale =
            bin(t, DXIL_BINOP_MUL, scale,
                fc(t, xe_texture_conversion_root(i->lod_bias_sixteenths * 2)));
      if (i->register_lod)
        scale = bin(t, DXIL_BINOP_MUL, scale, unary(t, 21, op->lod));
      for (j = 0; j < (i->dimension >= 2 ? 3u : 2u); ++j) {
        const XeDxilValue *gradient = k ? op->ddy : op->ddx;
        value = i->register_gradients &&
                        (components > 1 || !t->options.pixel_shader)
                    ? (i->dimension == 3 ? gradient[j]
                       : j >= components ? fc(t, 0)
                       : i->unnormalized
                           ? bin(t, DXIL_BINOP_SDIV, gradient[j], sizes[j])
                           : gradient[j])
                    : unary(t, 83 + k, grad_coordinates[j]);
        value = bin(t, DXIL_BINOP_MUL, value, scale);
        if (k)
          sample.ddy[j] = value;
        else
          sample.ddx[j] = value;
      }
    }
  } else {
    /* An implicit level has the larger one of the gradient biases in it. */
    if (computed) sample.mode = XE_DXIL_SAMPLE_BIAS;
    lod = vector_lane(t, t->conversion[f][2], computed ? 3 : 2);
    if (i->register_lod) lod = bin(t, DXIL_BINOP_ADD, op->lod, lod);
    if (i->lod_bias_sixteenths)
      lod = bin(t, DXIL_BINOP_ADD, lod,
                fc(t, (float)i->lod_bias_sixteenths / 16));
    sample.lod_or_bias = lod;
  }
  if (!i->dimension && computed && i->register_gradients && (components > 1 || !t->options.pixel_shader)) {
    scale = pick(t,wide,bin(t,DXIL_BINOP_SDIV,original_width,fc(t,8192)),fc(t,1));
    sample.ddx[0] = bin(t,DXIL_BINOP_MUL,sample.ddx[0],scale);
    sample.ddy[0] = bin(t,DXIL_BINOP_MUL,sample.ddy[0],scale);
    sample.ddx[1] = pick(t,wide,fc(t,0),sample.ddx[1]); sample.ddy[1] = pick(t,wide,fc(t,0),sample.ddy[1]);
  }
  /* All of the components at once, with two bits for each. */
  for (j = 0, k = 0; j < 4; ++j)
    if (op->result_components & (1u << j)) k |= 1u << (j * 2);
  any = cmp(t, DXIL_ICMP_NE, bin(t, DXIL_BINOP_AND, t->signs[f], ic(t, k * 3)),
            ic(t, 0));
  value = bin(t, DXIL_BINOP_XOR, bin(t, DXIL_BINOP_LSHR, t->signs[f], ic(t, 1)),
              ic(t, k));
  value = bin(t, DXIL_BINOP_AND, bin(t, DXIL_BINOP_AND, t->signs[f], value),
              ic(t, k));
  any_signed = cmp(t, DXIL_ICMP_NE, value, ic(t, 0));
  any_unsigned = cmp(t, DXIL_ICMP_NE, value, ic(t, k));
  if (i->dimension == 2) {
    needed[0] = any_unsigned; needed[1] = any_signed;
    if (!volume_samples(t,i,&sample,is_3d,sizes[2],(unsigned)sampler,texture,needed,volumes)) return 0;
    for (j = 0; j < 4; ++j) { unsigned_values[j] = volumes[0][j]; signed_values[j] = volumes[1][j]; }
  } else {
  if (!sample_if(t,any_unsigned,(unsigned)texture[0],(unsigned)sampler,&sample,unsigned_values) ||
      !sample_if(t,any_signed,(unsigned)texture[1],(unsigned)sampler,&sample,signed_values)) return 0;
  }
  for (j = 0; j < 4; ++j) result[j] = fc(t, 0);
  if (!decode_signs(t, f, op->result_components, any, unsigned_values,
                    signed_values, result))
    return 0;
  apply_scale(t, f, op->result_components, point, result);
  *io->current_block = t->current_block;
  return !t->alu.failed;
}
