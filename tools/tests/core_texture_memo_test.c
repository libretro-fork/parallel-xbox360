/* libretro/core_texture_memo.h: what is found is what was put last for that
 * very key, what is forgotten is gone, and neighbours do not share places. */
#include <stdio.h>
#include <stdlib.h>
#include "core_texture_memo.h"

#define CHECK(x) do { if (!(x)) { \
  printf("FAIL: %s:%d %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)
#define KEYS 4096u

static xe_texture_memo memo;
static char textures[KEYS];
static char present[KEYS];

/* As titles have them: the same size and format, one after the other. */
static void key_of(uint32_t i, uint32_t key[4])
{
  key[0] = (0x1000u + (i & 1023) * 0x20) | (1u << 17) | (255u << 19);
  key[1] = 255u | (1u << 13) | ((i >> 10) << 15);
  key[2] = 8u << 10 | (18u << 23);
  key[3] = i >> 11;
}

int main(void)
{
  uint32_t i, key[4], kept = 0, seed = 1;
  xe_texture_memo_clear(&memo);
  for (i = 0; i < KEYS; ++i) {
    key_of(i, key);
    CHECK(!xe_texture_memo_find(&memo, key));
  }
  for (i = 0; i < 256; ++i) {
    key_of(i, key);
    xe_texture_memo_put(&memo, key, &textures[i]);
  }
  for (i = 0; i < 256; ++i) {
    key_of(i, key);
    kept += xe_texture_memo_find(&memo, key) == &textures[i];
  }
  /* Half as many as places: by chance 200 would keep theirs. */
  printf("%u of 256 textures kept their place\n", (unsigned)kept);
  CHECK(kept >= 180);

  xe_texture_memo_clear(&memo);
  for (i = 0; i < 200000; ++i) {
    uint32_t which;
    void *found;
    seed = seed * 1664525u + 1013904223u;
    which = (seed >> 8) % KEYS;
    key_of(which, key);
    found = xe_texture_memo_find(&memo, key);
    CHECK(!found || (present[which] && found == &textures[which]));
    if (seed >> 30) {
      xe_texture_memo_put(&memo, key, &textures[which]);
      present[which] = 1;
      CHECK(xe_texture_memo_find(&memo, key) == &textures[which]);
    } else {
      xe_texture_memo_forget(&memo, key);
      present[which] = 0;
      CHECK(!xe_texture_memo_find(&memo, key));
    }
  }
  puts("texture memo: PASS");
  return 0;
}
