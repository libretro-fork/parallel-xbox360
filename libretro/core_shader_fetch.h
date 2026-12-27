/* What a pipeline needs to know of a texture fetch instruction, in a word:
 * fetches with the same word need the same textures and samplers. */
#ifndef XE_CORE_SHADER_FETCH_H
#define XE_CORE_SHADER_FETCH_H

#include <stdint.h>

/* First bit and width of each. */
#define XE_FETCH_OPCODE        0, 5
#define XE_FETCH_CONSTANT      5, 5
#define XE_FETCH_DIMENSION     10, 2
#define XE_FETCH_MAG           12, 2
#define XE_FETCH_MIN           14, 2
#define XE_FETCH_MIP           16, 2
#define XE_FETCH_ANISO         18, 3
#define XE_FETCH_USED          21, 1 /* writes something */
#define XE_FETCH_COMPUTED_LOD  22, 1
#define XE_FETCH_GRADIENTS     23, 1 /* from registers */

#define XE_FETCH_PUT_(shift, bits, value) \
  (((uint32_t)(value) & ((1u << (bits)) - 1u)) << (shift))
#define XE_FETCH_GET_(shift, bits, word) \
  (((uint32_t)(word) >> (shift)) & ((1u << (bits)) - 1u))
#define XE_FETCH_CALL_(macro, args) macro args
#define XE_FETCH_PUT(field, value) XE_FETCH_CALL_(XE_FETCH_PUT_, (field, value))
#define XE_FETCH_GET(field, word) XE_FETCH_CALL_(XE_FETCH_GET_, (field, word))

#endif
