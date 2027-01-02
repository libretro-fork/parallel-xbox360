/* Native pipeline publication, never a wire format. The handle is there once
 * and for good, or never. MSVC C89. */
#ifndef XE_CORE_PIPELINE_PUBLICATION_H
#define XE_CORE_PIPELINE_PUBLICATION_H
#include <stdint.h>
#include <retro_atomic.h>
#include <retro_inline.h>
enum {
  XE_PIPELINE_FAILED=1, XE_PIPELINE_PENDING=2,
  /* Asked for and not begun. */
  XE_PIPELINE_QUEUED=4
};
/* Who a request is for, the later the sooner. */
enum {
  XE_PIPELINE_WARMUP=0, /* ahead of time, with nothing that draws it so far */
  XE_PIPELINE_DRAWN=1,  /* draws that are left out until it is there */
  XE_PIPELINE_AWAITED=2 /* a draw that has to wait for it */
};
#define XE_PIPELINE_FOR_SHIFT 3
#define XE_PIPELINE_FOR_MASK (3<<XE_PIPELINE_FOR_SHIFT)
typedef struct xe_pipeline_publication {
  retro_atomic_64_t handle;
  retro_atomic_int_t flags;
  /* Of draws that are left out without it, see core_job_choice.h. */
  retro_atomic_int_t demand;
} xe_pipeline_publication;
static INLINE void xe_pipeline_publication_init(xe_pipeline_publication *p) {
  retro_atomic_64_init(&p->handle,0);
  retro_atomic_int_init(&p->flags,0);
  retro_atomic_int_init(&p->demand,0);
}
static INLINE uint64_t xe_pipeline_handle_load(const xe_pipeline_publication *p) {
  return (uint64_t)retro_atomic_load_acquire_64(&p->handle);
}
static INLINE unsigned xe_pipeline_flags_load(const xe_pipeline_publication *p) {
  return (unsigned)retro_atomic_load_acquire_int(&p->flags);
}
static INLINE int xe_pipeline_flag_load(const xe_pipeline_publication *p,unsigned bit) {
  return (xe_pipeline_flags_load(p) & bit) != 0;
}
static INLINE int xe_pipeline_is_pending(const void *state) {
  return xe_pipeline_flag_load((const xe_pipeline_publication *)state, XE_PIPELINE_PENDING);
}
static INLINE void xe_pipeline_flag_store(xe_pipeline_publication *p,unsigned bit,int value) {
  if(value) retro_atomic_fetch_or_int(&p->flags,(int)bit);
  else retro_atomic_fetch_and_int(&p->flags,~(int)bit);
}
/* Before its request goes to the creators. */
static INLINE void xe_pipeline_queue(xe_pipeline_publication *p,int who) {
  retro_atomic_fetch_and_int(&p->flags,~XE_PIPELINE_FOR_MASK);
  retro_atomic_fetch_or_int(&p->flags,XE_PIPELINE_PENDING|XE_PIPELINE_QUEUED|
      (who<<XE_PIPELINE_FOR_SHIFT));
}
/* A creator's, with a request: whether it is to make the pipeline. There may
 * be several requests for one, and only the first finds it. */
static INLINE int xe_pipeline_claim(xe_pipeline_publication *p) {
  return (retro_atomic_fetch_and_int(&p->flags,~XE_PIPELINE_QUEUED) &
      XE_PIPELINE_QUEUED)!=0;
}
/* A draw's, of one that is not begun: whether to ask again, sooner, for @who.
 * True once for each, unless it is given back with xe_pipeline_promote_failed.
 * Only the draws' thread has these two and xe_pipeline_queue. */
static INLINE int xe_pipeline_promote(xe_pipeline_publication *p,int who) {
  const int flags=retro_atomic_load_acquire_int(&p->flags);
  const int was=(flags & XE_PIPELINE_FOR_MASK)>>XE_PIPELINE_FOR_SHIFT;
  if(!(flags & XE_PIPELINE_QUEUED) || was>=who) return 0;
  /* Up only: 0 to 1 or 2, 1 to 2. */
  retro_atomic_fetch_add_int(&p->flags,(who-was)<<XE_PIPELINE_FOR_SHIFT);
  return 1;
}
/* No room for the request. */
static INLINE void xe_pipeline_promote_failed(xe_pipeline_publication *p) {
  retro_atomic_fetch_and_int(&p->flags,~XE_PIPELINE_FOR_MASK);
}
static INLINE void xe_pipeline_handle_store(xe_pipeline_publication *p,uint64_t handle) {
  retro_atomic_store_release_64(&p->handle,(int64_t)handle);
}
/* A creator's last access: who finds it not pending finds the handle. */
static INLINE void xe_pipeline_publish(xe_pipeline_publication *p,uint64_t handle) {
  xe_pipeline_handle_store(p,handle);
  retro_atomic_fetch_and_int(&p->flags,~XE_PIPELINE_PENDING);
}
/* Failure is permission for a warm-up retry. Publish it with pending cleared,
 * as the last access by the old creator: it must not clear a new retry's bit. */
static INLINE void xe_pipeline_publish_failure(xe_pipeline_publication *p) {
  int old,next;
  do {
    old=retro_atomic_load_acquire_int(&p->flags);
    next=(old & ~XE_PIPELINE_PENDING) | XE_PIPELINE_FAILED;
  } while(!retro_atomic_cas_int(&p->flags,old,next));
}
#endif
