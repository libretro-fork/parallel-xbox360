/* Real rthreads: fault marks the new pending map while GPU drains/clears the
 * detached map. Phase gates are test-only, for what is expected to be known.
 * Then the same with none: each mark is taken once it was made, by the batch
 * that is running or the next. */
#include <stdio.h>
#include <string.h>
#include <rthreads/rthreads.h>
#include <retro_atomic.h>
#include "core_resolve_rearm.h"
#define EPOCHS 2000
static struct shared_state {
  xe_resolve_rearm queue;
  retro_atomic_int_t phase, error;
  unsigned char expected[2][XE_MEMEXPORT_PAGE_COUNT];
} shared;
static void fault(void *opaque) {
  struct shared_state *s=(struct shared_state *)opaque;
  uint32_t epoch,j;
  for(epoch=0;epoch<EPOCHS;++epoch) {
    uint32_t destination=(epoch+1)&1;
    while(retro_atomic_load_acquire_int(&s->phase)!=(int)(epoch*2+1)) {}
    for(j=0;j<128;++j) {
      uint32_t base=((epoch*263+j*17)%XE_MEMEXPORT_PAGE_COUNT)*4096+(j&1?17:0);
      uint32_t size=j%7?29:8192,p,end=(base+size-1)>>12;
      if(end>=XE_MEMEXPORT_PAGE_COUNT)end=XE_MEMEXPORT_PAGE_COUNT-1;
      if(!xe_resolve_rearm_mark(&s->queue,base,size))retro_atomic_store_relaxed_int(&s->error,1);
      for(p=base>>12;p<=end;++p)s->expected[destination][p]=1;
    }
    retro_atomic_store_release_int(&s->phase,(int)(epoch*2+2));
  }
}
static void consume(struct shared_state *s,xe_memexport_cursor *cursor,uint32_t index) {
  xe_memexport_run run;
  uint32_t p,last=0;
  while(xe_memexport_next(cursor,&run)) {
    if(!run.size||run.base<last||(run.base&4095)||(run.size&4095))retro_atomic_store_relaxed_int(&s->error,1);
    for(p=last>>12;p<run.base>>12;++p)if(s->expected[index][p])retro_atomic_store_relaxed_int(&s->error,1);
    for(p=run.base>>12;p<(run.base+run.size)>>12;++p){
      if(!s->expected[index][p])retro_atomic_store_relaxed_int(&s->error,1);
      s->expected[index][p]=0;
    }
    last=run.base+run.size;
  }
  for(p=0;p<XE_MEMEXPORT_PAGE_COUNT;++p)if(s->expected[index][p])retro_atomic_store_relaxed_int(&s->error,1);
}
/* A marker makes a page's number go up and then marks it. Who takes the mark has
 * to see that number, or a later one. */
#define MARKERS 3
#define MARKS 60000
static retro_atomic_int_t numbers[64*MARKERS],taken[64*MARKERS],markers;
static void marker(void *opaque) {
  const int mine=(int)((retro_atomic_int_t *)opaque-numbers);
  uint32_t i;
  for(i=0;i<MARKS;++i) {
    const uint32_t at=(uint32_t)mine*64+(i*37)%64;
    retro_atomic_fetch_add_int(&numbers[at],1);
    /* Neighbours are in one word, and a marker's are far apart. */
    if(!xe_resolve_rearm_mark(&shared.queue,at*3*4096,4096))retro_atomic_store_relaxed_int(&shared.error,1);
  }
  retro_atomic_fetch_sub_int(&markers,1);
}
static void take(struct shared_state *s) {
  xe_memexport_cursor cursor;xe_memexport_run run;
  if(!xe_resolve_rearm_begin(&s->queue,&cursor))return;
  while(xe_memexport_next(&cursor,&run)) {
    const uint32_t page=run.base/4096;
    if(run.size!=4096||page%3||page/3>=64*MARKERS){retro_atomic_store_relaxed_int(&s->error,1);continue;}
    retro_atomic_store_relaxed_int(&taken[page/3],retro_atomic_load_acquire_int(&numbers[page/3]));
  }
  xe_resolve_rearm_finish(&s->queue);
}
static int free_running(struct shared_state *s) {
  sthread_t *threads[MARKERS];
  uint32_t i;
  retro_atomic_int_init(&markers,MARKERS);
  for(i=0;i<MARKERS;++i)if(!(threads[i]=sthread_create(marker,&numbers[i])))return 1;
  while(retro_atomic_load_acquire_int(&markers))take(s);
  for(i=0;i<MARKERS;++i)sthread_join(threads[i]);
  take(s);
  for(i=0;i<64*MARKERS;++i)if(retro_atomic_load_relaxed_int(&taken[i])!=retro_atomic_load_relaxed_int(&numbers[i]))return 1;
  return 0;
}
int main(void) {
  struct shared_state *s=&shared;
  sthread_t *thread;
  uint32_t epoch;
  xe_resolve_rearm_reset(&s->queue);
  xe_resolve_rearm_mark(&s->queue,4095,2);s->expected[0][0]=s->expected[0][1]=1;
  thread=sthread_create(fault,s);if(!thread)return 1;
  for(epoch=0;epoch<EPOCHS;++epoch) {
    xe_memexport_cursor cursor;
    if(!xe_resolve_rearm_begin(&s->queue,&cursor))return 1;
    retro_atomic_store_release_int(&s->phase,(int)(epoch*2+1));
    consume(s,&cursor,epoch&1);
    xe_resolve_rearm_finish(&s->queue);
    while(retro_atomic_load_acquire_int(&s->phase)!=(int)(epoch*2+2)) {}
  }
  sthread_join(thread);
  {xe_memexport_cursor cursor;
   if(!xe_resolve_rearm_begin(&s->queue,&cursor))return 1;
   consume(s,&cursor,EPOCHS&1);xe_resolve_rearm_finish(&s->queue);}
  if(free_running(s))return 1;
  if(retro_atomic_load_relaxed_int(&s->error))return 1;
  puts("Rearm rthreads: 2000 detached leases and 256000 concurrent next-batch marks preserve exact page unions; borrowed map stays stable through finish");return 0;
}
