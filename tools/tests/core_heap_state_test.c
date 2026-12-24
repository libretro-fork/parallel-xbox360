/* Allocation-free borrowed restore plans. MSVC C89. */
#include "libretro/core_heap_state.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do {if(!(x)) {fprintf(stderr,"heap plan line %u\n",(unsigned)__LINE__);exit(1);}} while(0)
typedef struct test_page { uint32_t base,count,state; } test_page;
static void encode(uint64_t *out,const test_page *pages,unsigned count) {
  while(count--) out[count]=xe_page_make(pages[count].base,pages[count].count,3,3,pages[count].state);
}
static void check_pattern(unsigned mask) {
  unsigned char storage[8*sizeof(uint64_t)+1];
  xe_heap_state view;
  uint64_t page;
  xe_heap_scan scan={0,0};
  xe_heap_run run;
  unsigned i,seen=0,expected=0,runs=0;
  for(i=0;i<8;++i) {
    page=0;
    if(mask&(1u<<i)) {page=xe_page_make(i,1,3,3,3);++expected;}
    memcpy(storage+1+i*sizeof(page),&page,sizeof(page));
  }
  CHECK(xe_heap_state_plan(&view,storage+1,8,4096,1));
  CHECK(view.entries==storage+1 && !view.data && view.data_bytes==(size_t)expected*4096);
  while(xe_heap_state_next(&view,&scan,&run)) {
    CHECK(run.count && run.offset==(size_t)seen*4096 && run.bytes==(size_t)run.count*4096);
    for(i=run.first;i<run.first+run.count;++i) {CHECK(i<8 && (mask&(1u<<i)));++seen;}
    ++runs;
  }
  CHECK(seen==expected && runs<=4 && scan.offset==view.data_bytes);
  CHECK(!xe_heap_state_next(&view,&scan,&run));
  CHECK(xe_heap_state_plan(&view,storage+1,8,4096,0));
  scan.page=scan.offset=0;CHECK(!view.data_bytes && !xe_heap_state_next(&view,&scan,&run));
}
int main(void) {
  test_page pages[16];
  uint64_t table[16];
  xe_heap_state view,original;
  xe_heap_scan scan={0,0};
  xe_heap_run run;
  unsigned mask,i;
  for(mask=0;mask<256;++mask) check_pattern(mask);
  memset(pages,0,sizeof(pages));
  for(i=0;i<16;++i) {pages[i].base=0;pages[i].count=16;pages[i].state=3;}
  CHECK((encode(table,pages,16),xe_heap_state_plan(&view,table,16,4096,1)));
  CHECK(xe_heap_state_next(&view,&scan,&run) && run.first==0 && run.count==16 && run.bytes==65536);
  CHECK(!xe_heap_state_next(&view,&scan,&run));
  original=view;encode(table,pages,16);table[15]|=(uint64_t)1<<XE_PAGE_BITS;
  CHECK(!xe_heap_state_plan(&view,table,16,4096,1));
  CHECK(view.entries==original.entries && view.data==original.data &&
      view.pages==original.pages &&
      view.page_bytes==original.page_bytes && view.data_bytes==original.data_bytes &&
      view.contents==original.contents);
  pages[15].base=16;CHECK(!(encode(table,pages,16),xe_heap_state_plan(&view,table,16,4096,1)));
  pages[15].base=0;pages[15].count=17;CHECK(!(encode(table,pages,16),xe_heap_state_plan(&view,table,16,4096,1)));
  pages[15].count=0;CHECK(!(encode(table,pages,16),xe_heap_state_plan(&view,table,16,4096,1)));
  pages[15].count=16;
  CHECK(!xe_heap_state_plan(&view,NULL,16,4096,1));
  CHECK(!xe_heap_state_plan(&view,table,SIZE_MAX,4096,1));
  CHECK(!(encode(table,pages,16),xe_heap_state_plan(&view,table,16,0,1)));
  CHECK((encode(table,pages,16),xe_heap_state_plan(&view,table,16,UINT32_MAX,1)));
  scan.page=scan.offset=0;
  for(i=0;i<16;++i) CHECK(xe_heap_state_next(&view,&scan,&run) && run.count==1 && run.bytes==UINT32_MAX);
  CHECK(!xe_heap_state_next(&view,&scan,&run));
  for(i=0;i<16;++i) pages[i].state=1;
  pages[8].state=2;
  CHECK((encode(table,pages,16),xe_heap_state_plan(&view,table,16,4096,1)));
  CHECK(view.data_bytes==4096);
  scan.page=scan.offset=0;
  CHECK(xe_heap_state_next(&view,&scan,&run) && run.first==8 && run.count==1);
  CHECK(!xe_heap_state_next(&view,&scan,&run));
  CHECK(xe_heap_state_plan(&view,NULL,0,4096,1));
  CHECK(!view.data_bytes);
  scan.page=scan.offset=0;CHECK(!xe_heap_state_next(&view,&scan,&run));
  puts("PASS: borrowed heap plans, all 256 sparse patterns, alias metadata, failed publication and native commit overflow splitting");return 0;
}
