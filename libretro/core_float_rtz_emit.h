/* Backend-neutral integer SSA recipe for exact finite binary32 RTZ+FTZ.
 * MSVC C89. No new buffers/arrays: values belong to the caller's IR arena.
 * Both backend adapters must preserve 32-bit wrap and defined CLZ(0)=32. */
#ifndef XE_CORE_FLOAT_RTZ_EMIT_H
#define XE_CORE_FLOAT_RTZ_EMIT_H
#include <stdint.h>
#include "../third_party/libretro-common/include/retro_inline.h"
typedef uintptr_t xe_rtz_id;
enum xe_rtz_opcode {
   XE_RTZ_CONST,XE_RTZ_ADD,XE_RTZ_SUB,XE_RTZ_MUL,XE_RTZ_AND,XE_RTZ_OR,XE_RTZ_XOR,
   XE_RTZ_SHL,XE_RTZ_SHR,XE_RTZ_EQ,XE_RTZ_ULT,XE_RTZ_ULE,XE_RTZ_UGE,
   XE_RTZ_BOOL_AND,XE_RTZ_SELECT,XE_RTZ_CLZ,XE_RTZ_MUL_TRUNC16,
   /* Of the floats that the bits are: no contraction, no reassociation, either
    * neighbor of the exact result, denormals as the device likes. */
   XE_RTZ_FADD,XE_RTZ_FSUB,XE_RTZ_FLT
};
typedef struct xe_rtz_emitter {
   void *context;
   xe_rtz_id (*emit)(void *,unsigned,xe_rtz_id,xe_rtz_id,xe_rtz_id,uint32_t);
   int failed;
} xe_rtz_emitter;
static INLINE xe_rtz_id xe_rtz_node(xe_rtz_emitter *e,unsigned op,xe_rtz_id a,xe_rtz_id b,xe_rtz_id c,uint32_t literal) {
   xe_rtz_id result;
   if(!e || e->failed || !e->emit)return 0;
   if(op!=XE_RTZ_CONST && (!a || (op!=XE_RTZ_CLZ && !b) || (op==XE_RTZ_SELECT && !c))) {e->failed=1;return 0;}
   result=e->emit(e->context,op,a,b,c,literal);
   if(!result)e->failed=1;
   return result;
}
#define RC(x) xe_rtz_node(e,XE_RTZ_CONST,0,0,0,(x))
#define RB(op,a,b) xe_rtz_node(e,XE_RTZ_##op,(a),(b),0,0)
#define RS(c,a,b) xe_rtz_node(e,XE_RTZ_SELECT,(c),(a),(b),0)
static INLINE xe_rtz_id xe_rtz_emit_flush(xe_rtz_emitter *e,xe_rtz_id bits) {
   xe_rtz_id exponent=RB(AND,bits,RC(UINT32_C(0x7f800000)));
   return RS(RB(EQ,exponent,RC(0)),RB(AND,bits,RC(UINT32_C(0x80000000))),bits);
}
/* Lend the already-required zero-exponent predicate to native SM3 multiply.
 * The original flush recipe remains unchanged for all other callers. */
static INLINE xe_rtz_id xe_rtz_emit_flush_classified(xe_rtz_emitter *e,
      xe_rtz_id bits,xe_rtz_id *zero_exponent) {
   xe_rtz_id exponent,zero,result;
   if(!zero_exponent){if(e)e->failed=1;return 0;}
   *zero_exponent=0;
   if(!e || !e->emit || e->failed || !bits){if(e)e->failed=1;return 0;}
   exponent=RB(AND,bits,RC(UINT32_C(0x7f800000)));
   zero=RB(EQ,exponent,RC(0));
   result=RS(zero,RB(AND,bits,RC(UINT32_C(0x80000000))),bits);
   if(e->failed || !result)return 0;
   *zero_exponent=zero;
   return result;
}
static INLINE xe_rtz_id xe_rtz_emit_add(xe_rtz_emitter *e,xe_rtz_id a,xe_rtz_id b,xe_rtz_id native_result) {
   xe_rtz_id z=RC(0),one=RC(1),c23=RC(23),mask=RC(UINT32_C(0x7fffffff));
   xe_rtz_id frac=RC(UINT32_C(0x7fffff)),hidden=RC(UINT32_C(0x800000)),signmask=RC(UINT32_C(0x80000000));
   xe_rtz_id aa=RB(AND,a,mask),bb=RB(AND,b,mask),ea=RB(SHR,aa,c23),eb=RB(SHR,bb,c23);
   xe_rtz_id finite=RB(BOOL_AND,RB(ULT,ea,RC(255)),RB(ULT,eb,RC(255)));
   xe_rtz_id swap,magnitude_large,magnitude_small,le,se,la,lb,sign,sa,sb,diff,shift,jam,sum,carry,exponent,result,empty;
   aa=RS(RB(EQ,ea,z),z,aa);bb=RS(RB(EQ,eb,z),z,bb);
   swap=RB(ULT,aa,bb);
   magnitude_large=RS(swap,bb,aa);magnitude_small=RS(swap,aa,bb);le=RS(swap,eb,ea);se=RS(swap,ea,eb);
   la=RS(swap,b,a);lb=RS(swap,a,b);sign=RB(AND,la,signmask);
   sa=RS(RB(EQ,le,z),z,RB(SHL,RB(OR,RB(AND,magnitude_large,frac),hidden),RC(3)));
   sb=RS(RB(EQ,se,z),z,RB(SHL,RB(OR,RB(AND,magnitude_small,frac),hidden),RC(3)));
   diff=RB(SUB,le,se);shift=RS(RB(UGE,diff,RC(31)),RC(31),diff);
   jam=RS(RB(EQ,diff,z),z,RS(RB(EQ,RB(SHL,sb,RB(AND,RB(SUB,RC(32),shift),RC(31))),z),z,one));
   sb=RB(OR,RB(SHR,sb,shift),jam);
   sum=RS(RB(EQ,RB(AND,RB(XOR,la,lb),signmask),z),RB(ADD,sa,sb),RB(SUB,sa,sb));
   empty=RB(EQ,sum,z);carry=RB(SHR,sum,RC(27));
   sum=RS(RB(EQ,carry,z),sum,RB(OR,RB(SHR,sum,one),RB(AND,sum,one)));
   shift=RB(SUB,xe_rtz_node(e,XE_RTZ_CLZ,sum,0,0,0),RC(5));
   exponent=RB(ADD,le,carry);
   result=RB(OR,sign,RB(OR,RB(SHL,RB(SUB,exponent,shift),c23),RB(AND,RB(SHR,RB(SHL,sum,shift),RC(3)),frac)));
   result=RS(RB(UGE,RB(SUB,exponent,shift),RC(255)),RB(OR,sign,RC(UINT32_C(0x7f7fffff))),result);
   result=RS(RB(ULE,exponent,shift),sign,result);
   result=RS(empty,RB(AND,RB(AND,a,b),signmask),result);
   result=RS(finite,result,native_result);
   return e && !e->failed?result:0;
}
static INLINE xe_rtz_id xe_rtz_emit_mul(xe_rtz_emitter *e,xe_rtz_id a,xe_rtz_id b,xe_rtz_id native_result) {
   xe_rtz_id z=RC(0),c23=RC(23),mask=RC(255);
   xe_rtz_id ea=RB(AND,RB(SHR,a,c23),mask),eb=RB(AND,RB(SHR,b,c23),mask);
   xe_rtz_id finite=RB(BOOL_AND,RB(ULT,ea,mask),RB(ULT,eb,mask));
   xe_rtz_id sign=RB(AND,RB(XOR,a,b),RC(UINT32_C(0x80000000)));
   xe_rtz_id frac=RC(UINT32_C(0x7fffff)),hidden=RC(UINT32_C(0x800000));
   xe_rtz_id sa=RB(OR,RB(AND,a,frac),hidden),sb=RB(OR,RB(AND,b,frac),hidden);
   /* Exact bits[47:16] of the significand product, from native 32x32 extended
    * multiply. Neither backend declares or requires 64-bit shader integers. */
   xe_rtz_id high=RB(MUL_TRUNC16,sa,sb);
   xe_rtz_id carry=RB(SHR,high,RC(31)),exponent=RB(ADD,RB(ADD,ea,eb),carry);
   xe_rtz_id result=RB(OR,sign,RB(OR,RB(SHL,RB(SUB,exponent,RC(127)),c23),RB(AND,RB(SHR,high,RB(ADD,RC(7),carry)),frac)));
   result=RS(RB(UGE,exponent,RC(382)),RB(OR,sign,RC(UINT32_C(0x7f7fffff))),result);
   result=RS(RB(ULE,exponent,RC(127)),sign,result);
   result=RS(RB(EQ,ea,z),sign,RS(RB(EQ,eb,z),sign,result));
   result=RS(finite,result,native_result);
   return e && !e->failed?result:0;
}
/* The two below give the same bits as the two above, for less than half of the
 * work in a sum. They have the device add or multiply: that is one of the two
 * floats next to the exact result, and one step back toward zero if it is the
 * farther one. */

/* @clean: 1 if a is no denormal for sure, 2 if b is not. */
static INLINE xe_rtz_id xe_rtz_emit_add_native(xe_rtz_emitter *e,xe_rtz_id a,xe_rtz_id b,unsigned clean) {
   xe_rtz_id z=RC(0),magnitude=RC(UINT32_C(0x7fffffff)),signmask=RC(UINT32_C(0x80000000));
   xe_rtz_id aa=RB(AND,a,magnitude),bb=RB(AND,b,magnitude);
   xe_rtz_id swap,large,small,sign,sum,rest,away,result,empty;
   if(!(clean&1))a=RS(RB(ULT,aa,RC(UINT32_C(0x800000))),RB(AND,a,signmask),a);
   if(!(clean&2))b=RS(RB(ULT,bb,RC(UINT32_C(0x800000))),RB(AND,b,signmask),b);
   swap=RB(ULT,aa,bb);
   large=RS(swap,b,a);small=RS(swap,a,b);sign=RB(AND,large,signmask);
   sum=RB(FADD,a,b);
   /* Exact, as the sum is rounded at most once: what of the small one went in.
    * More than there was, seen along the sign of the sum, and it was rounded
    * away from zero. If this is flushed the small one is still larger than it.
    * Infinities from finite ones come out as the largest finite value, and a
    * NaN or an infinity that was there before is not less than anything. */
   rest=RB(FSUB,sum,large);
   away=RB(FLT,RB(XOR,small,sign),RB(XOR,rest,sign));
   result=RB(SUB,sum,RS(away,RC(1),z));
   empty=RB(EQ,RB(AND,result,RC(UINT32_C(0x7f800000))),z);
   /* -0 of two that cancel would be that of the larger one. */
   sign=RS(RB(EQ,RB(XOR,a,b),signmask),z,sign);
   result=RS(empty,sign,result);
   return e && !e->failed?result:0;
}
/* @product is the device's. A denormal operand is for the caller to take care
 * of, unless the two are the same: a shader model 3 product is 0 then. The
 * device rounds to nearest if the product is too large for a float. */
static INLINE xe_rtz_id xe_rtz_emit_mul_native(xe_rtz_emitter *e,xe_rtz_id a,xe_rtz_id b,xe_rtz_id product) {
   xe_rtz_id z=RC(0),one=RC(1),c23=RC(23),frac=RC(UINT32_C(0x7fffff)),hidden=RC(UINT32_C(0x800000));
   xe_rtz_id magnitude=RC(UINT32_C(0x7fffffff)),infinity=RC(UINT32_C(0x7f800000));
   xe_rtz_id low,shift,away,finite,size,result;
   /* Floats next to each other differ in the last bit. That of the one toward
    * zero is in the low half of the product of the significands, at 23 or 24:
    * 150 + the exponent of the product - those of the two. */
   low=RB(MUL,RB(OR,RB(AND,a,frac),hidden),RB(OR,RB(AND,b,frac),hidden));
   shift=RB(SUB,RB(SUB,RB(SHR,product,c23),RB(SHR,a,c23)),RB(SHR,b,c23));
   shift=RB(AND,RB(ADD,shift,RC(150)),RC(31));
   away=RB(AND,RB(XOR,RB(SHR,low,shift),product),one);
   finite=RB(BOOL_AND,RB(ULT,RB(AND,a,magnitude),infinity),RB(ULT,RB(AND,b,magnitude),infinity));
   size=RB(AND,product,magnitude);
   away=RS(RB(UGE,size,infinity),RS(finite,one,z),away);
   /* Below the smallest normal value with the step, or without. */
   result=RS(RB(ULT,size,RB(ADD,away,hidden)),RB(AND,product,RC(UINT32_C(0x80000000))),RB(SUB,product,away));
   return e && !e->failed?result:0;
}
#undef RC
#undef RB
#undef RS
#endif
