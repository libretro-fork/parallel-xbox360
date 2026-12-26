/* Watched ranges against a plain list, with writes that meet some of them. */
#include "libretro/core_memory_watch.h"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define PLAIN 700

static xe_memory_watch w;
static struct { xe_watch *watch; uint32_t first, last; uint64_t number; int live, met; } plain[PLAIN];
static uint32_t seed = 1;
static uint32_t rnd(uint32_t below) {
  seed = seed * 1103515245u + 12345u;
  return (seed >> 8) % below;
}

/* Every list has what it should, linked both ways, and nothing is lost. */
static void check_all(uint32_t log2) {
  uint32_t i, live = 0, places = 0, listed = 0, number, before;
  for (i = 0; i < PLAIN; ++i) {
    if (!plain[i].live) continue;
    ++live;
    places += (plain[i].last << log2 >> XE_WATCH_STRETCH_LOG2) - (plain[i].first << log2 >> XE_WATCH_STRETCH_LOG2) + 1;
    CHECK(plain[i].watch->place && plain[i].watch->argument == plain[i].number);
    CHECK(w.places[plain[i].watch->place - 1].first == plain[i].first);
  }
  for (i = 0; i < XE_WATCH_STRETCHES; ++i)
    for (before = 0, number = w.lists[i]; number; number = w.places[number - 1].after) {
      const xe_watch_place *place = &w.places[number - 1];
      CHECK(place->before == before && place->first << log2 >> XE_WATCH_STRETCH_LOG2 <= i &&
          place->last << log2 >> XE_WATCH_STRETCH_LOG2 >= i && w.watches[place->watch].place);
      before = number;
      ++listed;
    }
  CHECK(listed == places);
  for (i = w.watches_free, number = 0; i; i = w.watches[i - 1].next) ++number;
  CHECK(number + live == w.watches_used);
  for (i = w.places_free, number = 0; i; i = w.places[i - 1].further) ++number;
  CHECK(number + places == w.places_used);
}

static void write_pages(uint32_t first, uint32_t last) {
  xe_watch_cursor cursor;
  xe_watch hit;
  uint32_t i, hits = 0, wanted = 0;
  for (i = 0; i < PLAIN; ++i) {
    plain[i].met = 0;
    if (plain[i].live && plain[i].first <= last && plain[i].last >= first) ++wanted;
  }
  xe_memory_watch_written(&w, first, last, &cursor);
  while (xe_memory_watch_next(&w, &cursor, &hit)) {
    i = (uint32_t)(size_t)((char *)hit.data - (char *)0);
    CHECK(i < PLAIN && plain[i].live && !plain[i].met && plain[i].number == hit.argument);
    CHECK(plain[i].first <= last && plain[i].last >= first && !plain[i].watch->place);
    plain[i].met = 1;
    ++hits;
  }
  CHECK(!xe_memory_watch_next(&w, &cursor, &hit) && hits == wanted);
  for (i = 0; i < PLAIN; ++i) if (plain[i].met) plain[i].live = 0;
}

int main(void) {
  static const uint32_t logs[] = {12, 14, 16};
  uint32_t t, step, i, wide = 0;
  uint64_t number = 0;
  CHECK(!xe_memory_watch_add(&w, 0, 0));
  xe_memory_watch_free(&w);
  for (t = 0; t < 3; ++t) {
    const uint32_t log2 = logs[t], pages = 0x20000000u >> log2;
    CHECK(xe_memory_watch_init(&w, log2));
    for (step = 0; step < 40000; ++step) {
      const uint32_t what = rnd(100);
      uint32_t first = rnd(4) ? rnd(pages / 16) : pages - 1 - rnd(pages / 64);
      uint32_t last = first + (rnd(20) ? rnd(300) : rnd(pages / 8));
      if (last >= pages) last = pages - 1;
      if (what < 70) {
        for (i = 0; i < PLAIN && plain[i].live; ++i) {}
        if (i == PLAIN) continue;
        plain[i].watch = xe_memory_watch_add(&w, first, last);
        CHECK(plain[i].watch);
        plain[i].watch->data = (char *)0 + i;
        plain[i].watch->argument = ++number;
        plain[i].first = first; plain[i].last = last; plain[i].number = number; plain[i].live = 1;
        wide += last - first > (1u << (XE_WATCH_STRETCH_LOG2 - log2));
      } else if (what < 85) {
        i = rnd(PLAIN);
        if (!plain[i].live) continue;
        xe_memory_watch_remove(&w, plain[i].watch);
        plain[i].live = 0;
      } else {
        write_pages(first, rnd(10) ? first + (last - first) / 64 : last);
      }
      if (step % 64 == 0) check_all(log2);
    }
    write_pages(0, pages - 1);
    check_all(log2);
    for (i = 0; i < XE_WATCH_STRETCHES; ++i) CHECK(!w.lists[i]);
    xe_memory_watch_free(&w);
  }
  CHECK(wide > 100);
  /* Full of watches, then of places: what did not fit leaves nothing. */
  CHECK(xe_memory_watch_init(&w, 12));
  for (i = 0; i < XE_WATCHES; ++i) CHECK(xe_memory_watch_add(&w, i, i));
  CHECK(!xe_memory_watch_add(&w, 1, 1) && w.watches_used == XE_WATCHES);
  xe_memory_watch_remove(&w, &w.watches[77]);
  CHECK(xe_memory_watch_add(&w, 0, 0x1FFFF) && !xe_memory_watch_add(&w, 1, 1));
  xe_memory_watch_free(&w);
  CHECK(xe_memory_watch_init(&w, 12));
  for (i = 0; i < XE_WATCH_PLACES / XE_WATCH_STRETCHES; ++i) CHECK(xe_memory_watch_add(&w, 0, 0x1FFFF));
  CHECK(!xe_memory_watch_add(&w, 1, 1));
  xe_memory_watch_remove(&w, &w.watches[5]);
  CHECK(xe_memory_watch_add(&w, 1, 1) && !xe_memory_watch_add(&w, 0, 0x1FFFF));
  CHECK(xe_memory_watch_add(&w, 0, 0x1FFFF - 1024));
  xe_memory_watch_free(&w);
  puts("watched memory: PASS");
  return 0;
}
