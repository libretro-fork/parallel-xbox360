/* libretro/core_compared_pages.h between a title that writes pages at random
 * and a GPU whose copy must be the title's whenever a draw reads it. The
 * protection of the other pages is modelled: a write to a protected one is
 * noticed and takes the protection of its neighbours too. */
#include <stdio.h>
#include "core_compared_pages.h"

#define CHECK(x) do { if (!(x)) { \
  printf("FAIL: %s:%d %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)
#define PAGES 256u
#define LOG2 6u
#define SIZE (1u << LOG2)

static uint8_t title[PAGES * SIZE], gpu[PAGES * SIZE];
static uint8_t valid[PAGES];
static uint32_t seed = 1, protections, faults;

static uint32_t rnd(uint32_t n)
{
  seed = seed * 1664525u + 1013904223u;
  return (seed >> 8) % n;
}

static uint64_t hash_of(const void *data, size_t size)
{
  const uint8_t *bytes = (const uint8_t*)data;
  uint64_t hash = ((uint64_t)0xCBF29CE4u << 32) | 0x84222325u;
  while (size--) hash = (hash ^ *bytes++) * (((uint64_t)1 << 40) | 0x1B3u);
  return hash;
}

static void title_writes(uint32_t page)
{
  title[page * SIZE + rnd(SIZE)] = (uint8_t)rnd(256);
  if (valid[page]) {
    uint32_t i, first = page & ~7u;
    for (i = first; i < first + 8; ++i) valid[i] = 0;
    ++faults;
  }
}

/* A draw reads pages: what the GPU has is brought up to date first. */
static int draw(xe_compared_pages *s, uint32_t first, uint32_t last,
    uint32_t batch, uint32_t frame)
{
  xe_upload_range in[PAGES], out[PAGES];
  uint32_t i, page, count = 0, room = 0;
  for (page = first; page <= last; ++page) {
    if (valid[page]) continue;
    if (count && in[count - 1].first + in[count - 1].second == page) {
      ++in[count - 1].second;
    } else {
      in[count].first = page;
      in[count++].second = 1;
    }
  }
  for (i = 0; i < count; ++i) room += (in[i].second + 1) / 2;
  if (s) {
    count = xe_compared_pages_filter(s, in, count, title, batch, frame,
        hash_of, out);
    CHECK(count <= room);
  } else {
    memcpy(out, in, sizeof(out));
  }
  for (i = 0; i < count; ++i) {
    uint32_t others = out[i].first, n;
    const uint32_t end = out[i].first + out[i].second - 1;
    CHECK(out[i].second && out[i].first >= first && end <= last);
    CHECK(!i || out[i].first > out[i - 1].first + out[i - 1].second - 1);
    memcpy(gpu + out[i].first * SIZE, title + out[i].first * SIZE,
        out[i].second * SIZE);
    if (s) {
      while ((n = xe_compared_pages_others(s, &others, end)) != 0) {
        ++protections;
        for (page = others; page < others + n; ++page) {
          CHECK(!xe_compared_pages_has(s, page) && !valid[page]);
          valid[page] = 1;
        }
        others += n;
      }
    } else {
      ++protections;
      memset(valid + others, 1, out[i].second);
    }
  }
  CHECK(!memcmp(gpu + first * SIZE, title + first * SIZE,
      (last - first + 1) * SIZE));
  return 0;
}

/* Frames as titles have them: a ring filled a page or two for a draw, next to
 * meshes that stay as they are. */
static int frames(xe_compared_pages *s, uint32_t count)
{
  uint32_t frame, i, batch = 1;
  memset(valid, 0, sizeof(valid));
  protections = faults = 0;
  for (frame = 0; frame < count; ++frame) {
    for (i = 0; i < 32; i += 2) {
      title_writes(i);
      title_writes(i + 1);
      ++batch;
      if (draw(s, i, i + 1, batch, frame)) return 1;
      if (draw(s, 64 + i, 64 + i + 3, batch, frame)) return 1;
      if (draw(s, i, i + 1, batch, frame)) return 1;
    }
  }
  return 0;
}

int main(void)
{
  xe_compared_pages s;
  uint32_t i, batch = 1, frame = 0, first, old_protections, old_faults;
  uint32_t compared = 0;

  CHECK(!xe_compared_pages_init(&s, 0, LOG2) && !s.page_count);
  xe_compared_pages_drop(&s, 0, PAGES - 1);
  xe_compared_pages_clear(&s);
  CHECK(!xe_compared_pages_has(&s, 0));
  first = 3;
  CHECK(xe_compared_pages_others(&s, &first, 9) == 7 && first == 3);

  if (frames(NULL, 100)) return 1;
  old_protections = protections;
  old_faults = faults;
  CHECK(xe_compared_pages_init(&s, PAGES, LOG2));
  if (frames(&s, 100)) return 1;
  printf("a ring: %u protections and %u faults, were %u and %u\n",
      (unsigned)protections, (unsigned)faults, (unsigned)old_protections,
      (unsigned)old_faults);
  CHECK(protections * 10 < old_protections && faults * 10 < old_faults);
  CHECK(s.count == 32);

  /* The title stops writing it: protected again after a while, for good. */
  for (i = 0; i < 2 * XE_COMPARED_QUIET; ++i)
    if (draw(&s, 0, 31, 100000 + i, 100 + i)) return 1;
  CHECK(!s.count);
  for (i = 0; i < 32; ++i) CHECK(valid[i]);
  xe_compared_pages_free(&s);

  /* Anything at any time. */
  CHECK(xe_compared_pages_init(&s, PAGES, LOG2));
  memset(valid, 0, sizeof(valid));
  for (i = 0; i < 300000; ++i) {
    const uint32_t what = rnd(64), page = rnd(PAGES);
    /* Most of it in a few places, so that some are hot. */
    const uint32_t near_page = (page & 15) + 16 * (page >> 6);
    if (what < 24) {
      title_writes(near_page);
      ++batch;
    } else if (what < 60) {
      const uint32_t last = near_page + rnd(12);
      if (draw(&s, near_page, last, batch, frame)) return 1;
    } else if (what < 62) {
      ++frame;
    } else if (what == 62) {
      /* The GPU writes there itself. */
      xe_compared_pages_drop(&s, page, page);
      memset(title + page * SIZE, (int)rnd(256), SIZE);
      memcpy(gpu + page * SIZE, title + page * SIZE, SIZE);
      valid[page] = 1;
      CHECK(!xe_compared_pages_has(&s, page));
    } else if (!rnd(50)) {
      /* The GPU's memory is made anew. */
      xe_compared_pages_clear(&s);
      memset(valid, 0, sizeof(valid));
      memset(gpu, 0xEE, sizeof(gpu));
    }
    compared += s.count;
  }
  CHECK(compared / 300000 > 8);
  for (first = i = 0; i < PAGES; ++i) first += xe_compared_pages_has(&s, i) != 0;
  CHECK(first == s.count);
  xe_compared_pages_free(&s);
  puts("compared pages: PASS");
  return 0;
}
