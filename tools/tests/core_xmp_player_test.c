/* The title's playlists and what is on: by hand, against a plain model, and
 * from many threads with one worker. */
#include "libretro/core_xmp_player.h"
#include <rthreads/rthreads.h>
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void test_texts(void) {
  const uint8_t text[8] = {0, 'a', 0, 'b', 0, 'c', 0, 0};
  uint16_t out[4], a;
  memcpy(&a, text, 2);
  memset(out, 0xFF, sizeof(out));
  xe_xmp_text(out, 4, text, 4);
  CHECK(out[0] == a && out[2] && !out[3]);
  memset(out, 0xFF, sizeof(out));
  xe_xmp_text(out, 3, text, 4); /* the record is shorter */
  CHECK(out[1] && !out[2] && out[3] == 0xFFFF);
  xe_xmp_text(out, 4, text, 1); /* the title's memory is */
  CHECK(out[0] == a && !out[1]);
  xe_xmp_text(out, 4, NULL, 4);
  CHECK(!out[0]);
}

static void test_order(void) {
  uint32_t count, i, song, seen[40];
  int wrapped, shuffle;
  for (count = 0; count < 40; ++count) {
    xe_xmp_playlist *list = xe_xmp_playlist_new(count);
    CHECK(list);
    list->first_song = 0x7FFFFFF0u;
    xe_xmp_playlist_shuffle(list, count * 77);
    for (shuffle = 0; shuffle < 2; ++shuffle) {
      memset(seen, 0, sizeof(seen));
      song = xe_xmp_playlist_step(list, 0, 1, shuffle, &wrapped);
      if (!count) CHECK(!song);
      if (!song) continue;
      for (i = 0; i < count; ++i) {
        uint32_t next = xe_xmp_playlist_step(list, song, 1, shuffle, &wrapped);
        ++seen[song - list->first_song];
        CHECK(wrapped == (i + 1 == count));
        if (next) CHECK(xe_xmp_playlist_step(list, next, -1, shuffle, &wrapped) == song);
        if (!next) break;
        song = next;
      }
      if (i == count) for (i = 0; i < count; ++i) CHECK(seen[i] == 1);
    }
    CHECK(!xe_xmp_playlist_step(list, list->first_song + count, 1, 0, &wrapped));
    xe_xmp_playlist_free(list);
  }
}

static void test_library(void) {
  xe_xmp_library library;
  uint32_t handle[100], first[100], i;
  xe_xmp_slot *slot;
  xe_xmp_library_init(&library);
  CHECK(!xe_xmp_library_find(&library, 1, 0));
  for (i = 0; i < 100; ++i) {
    handle[i] = xe_xmp_library_add(&library, xe_xmp_playlist_new(i % 5), &first[i]);
    CHECK(handle[i] == i + 1);
  }
  for (i = 0; i < 100; ++i) {
    slot = xe_xmp_library_find(&library, handle[i], 0);
    CHECK(slot && slot->list->count == i % 5 && slot->list->first_song == first[i]);
    xe_xmp_release(slot);
    slot = xe_xmp_library_find(&library, 0, first[i]);
    if (i % 5) { CHECK(slot && slot->list->handle == handle[i]); }
    if (slot) xe_xmp_release(slot);
  }
  /* Removed while it is looked at. */
  slot = xe_xmp_library_find(&library, handle[9], 0);
  CHECK(slot && xe_xmp_library_remove(slot) && !xe_xmp_library_remove(slot));
  CHECK(!xe_xmp_library_find(&library, handle[9], 0) && slot->list->count == 4);
  xe_xmp_release(slot);
  CHECK(!slot->list);
  i = xe_xmp_library_add(&library, xe_xmp_playlist_new(1), &first[0]);
  CHECK(i == 101 && slot->list && slot->list->handle == 101);
  xe_xmp_library_free(&library);
}

static void test_control(void) {
  xe_xmp_control c;
  uint32_t turn, other, second;
  xe_xmp_control_init(&c);
  CHECK(!xe_xmp_take(&c, &turn) && !xe_xmp_current(&c) && !xe_xmp_open(&c, &turn));
  CHECK(xe_xmp_stop(&c, 0, 0) == XE_XMP_IDLE);
  xe_xmp_start(&c, 5);
  CHECK(xe_xmp_state(&c) == XE_XMP_IDLE && xe_xmp_current(&c) == 5);
  CHECK(xe_xmp_take(&c, &turn) == 5 && xe_xmp_open(&c, &other) && other == turn);
  CHECK(xe_xmp_begin(&c, turn) == XE_XMP_PLAYING && !xe_xmp_begin(&c, turn));
  CHECK(xe_xmp_state(&c) == XE_XMP_PLAYING && !xe_xmp_take(&c, &other));
  CHECK(!xe_xmp_pause(&c, 0) && xe_xmp_pause(&c, 1) && !xe_xmp_pause(&c, 1));
  CHECK(xe_xmp_turn_state(&c, turn) == XE_XMP_PAUSED && xe_xmp_finish(&c, turn, 9, 0) == -1);
  /* Replaced: what the worker does for the old one changes nothing. */
  xe_xmp_start(&c, 6);
  CHECK(xe_xmp_turn_state(&c, turn) == XE_XMP_IDLE);
  CHECK(!xe_xmp_finish(&c, turn, 9, 1) && xe_xmp_open(&c, &other) && other == turn);
  xe_xmp_done(&c);
  CHECK(!xe_xmp_open(&c, &other) && xe_xmp_take(&c, &second) == 6 && second != turn);
  /* Only one of these songs. */
  CHECK(xe_xmp_stop(&c, 7, 3) == XE_XMP_IDLE && xe_xmp_current(&c) == 6);
  CHECK(xe_xmp_stop(&c, 4, 3) == XE_XMP_STARTING && !xe_xmp_current(&c));
  CHECK(xe_xmp_last(&c) == 6 && xe_xmp_open(&c, &other) && other == second);
  CHECK(!xe_xmp_begin(&c, second));
  xe_xmp_done(&c);
  /* To its end, and on. */
  xe_xmp_start(&c, 7);
  CHECK(xe_xmp_take(&c, &turn) == 7 && xe_xmp_begin(&c, turn) == XE_XMP_PLAYING);
  xe_xmp_done(&c);
  CHECK(xe_xmp_finish(&c, turn, 8, 0) == 1 && !xe_xmp_finish(&c, turn, 9, 0));
  /* Paused before the next one starts, which holds. */
  CHECK(!xe_xmp_pause(&c, 1) && xe_xmp_state(&c) == XE_XMP_IDLE);
  CHECK(xe_xmp_take(&c, &turn) == 8 && xe_xmp_begin(&c, turn) == XE_XMP_PAUSED);
  CHECK(xe_xmp_pause(&c, 0) && xe_xmp_state(&c) == XE_XMP_PLAYING);
  CHECK(xe_xmp_finish(&c, turn, 0, 0) == 1 && !xe_xmp_current(&c) && xe_xmp_last(&c) == 8);
  /* Not for one that is asked for later, nor when it is let go on. */
  xe_xmp_start(&c, 3); xe_xmp_pause(&c, 1); xe_xmp_start(&c, 4);
  xe_xmp_done(&c);
  CHECK(xe_xmp_take(&c, &turn) == 4 && xe_xmp_begin(&c, turn) == XE_XMP_PLAYING);
  CHECK(xe_xmp_pause(&c, 1) && xe_xmp_finish(&c, turn, 5, 1) == 1); /* failed */
  xe_xmp_pause(&c, 1); xe_xmp_pause(&c, 0); xe_xmp_done(&c);
  CHECK(xe_xmp_take(&c, &turn) == 5);
  xe_xmp_done(&c);
  /* Never heard of: the title was told nothing. */
  CHECK(!xe_xmp_finish(&c, turn, 0, 1) && !xe_xmp_current(&c));
}

/* Six threads make, play, stop and remove; one plays what is asked for. */
static xe_xmp_library shared;
static xe_xmp_control control;
static retro_atomic_int_t stop_worker;
static retro_atomic_int_t opened;

static void worker(void *unused) {
  uint32_t turn, song, spin;
  (void)unused;
  while (!retro_atomic_load_acquire_int(&stop_worker)) {
    xe_xmp_slot *slot;
    song = xe_xmp_take(&control, &turn);
    if (!song) continue;
    slot = xe_xmp_library_find(&shared, 0, song);
    if (slot) {
      CHECK(slot->list->songs[song - slot->list->first_song].track_number == slot->list->count);
      retro_atomic_fetch_add_int(&opened, 1);
      if (xe_xmp_begin(&control, turn))
        for (spin = 0; spin < 50 && xe_xmp_turn_state(&control, turn); ++spin) {}
      xe_xmp_release(slot);
    }
    xe_xmp_done(&control);
    while (xe_xmp_finish(&control, turn, song, 0) < 0 &&
           !retro_atomic_load_acquire_int(&stop_worker)) {}
  }
}
static void title(void *seed) {
  uint32_t i, j, first, handle, state = (uint32_t)(size_t)seed;
  for (i = 0; i < 20000; ++i) {
    uint32_t count = 1 + (state = state * 1103515245u + 12345u) / 65536u % 4;
    xe_xmp_playlist *list = xe_xmp_playlist_new(count);
    xe_xmp_slot *slot;
    for (j = 0; j < count; ++j) list->songs[j].track_number = count;
    handle = xe_xmp_library_add(&shared, list, &first);
    CHECK(handle);
    xe_xmp_start(&control, first + i % count);
    xe_xmp_pause(&control, 1);
    xe_xmp_pause(&control, 0);
    slot = xe_xmp_library_find(&shared, 0, xe_xmp_current(&control));
    if (slot) {
      CHECK(slot->list->songs[0].track_number == slot->list->count);
      xe_xmp_release(slot);
    }
    slot = xe_xmp_library_find(&shared, handle, 0);
    CHECK(slot && slot->list->first_song == first && slot->list->count == count);
    CHECK(xe_xmp_library_remove(slot));
    xe_xmp_release(slot);
    xe_xmp_stop(&control, first, count);
  }
}
static void test_threads(void) {
  sthread_t *threads[6], *plays;
  unsigned i;
  uint32_t turn;
  xe_xmp_library_init(&shared);
  xe_xmp_control_init(&control);
  retro_atomic_int_init(&stop_worker, 0);
  retro_atomic_int_init(&opened, 0);
  plays = sthread_create(worker, NULL);
  for (i = 0; i < 6; ++i) threads[i] = sthread_create(title, (void *)(size_t)(i + 1));
  for (i = 0; i < 6; ++i) sthread_join(threads[i]);
  retro_atomic_store_release_int(&stop_worker, 1);
  sthread_join(plays);
  CHECK(retro_atomic_load_acquire_int(&opened) > 0 && !xe_xmp_open(&control, &turn));
  for (i = 0; i < XE_XMP_SLOTS; ++i) CHECK(!shared.first.slot[i].list);
  xe_xmp_library_free(&shared);
}

int main(void) {
  test_texts();
  test_order();
  test_library();
  test_control();
  test_threads();
  puts("title music: PASS");
  return 0;
}
