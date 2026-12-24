#ifndef XENIA_LIBRETRO_CORE_XMP_PLAYER_H_
#define XENIA_LIBRETRO_CORE_XMP_PLAYER_H_

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>
#include <retro_inline.h>

/* A title's music: its playlists, and which song is on. The title's threads
 * ask from any number of threads, one worker plays. Nothing here locks or
 * waits. */

#define XE_XMP_TEXTS 5  /* title, artist, album, album artist, genre */
#define XE_XMP_TEXT_UNITS 40
#define XE_XMP_PATH_UNITS 260

/* Texts are UTF-16 as the title's memory has it, and always end. */
typedef struct xe_xmp_song {
  uint16_t text[XE_XMP_TEXTS][XE_XMP_TEXT_UNITS];
  uint16_t path[XE_XMP_PATH_UNITS];
  uint32_t track_number;
  uint32_t duration_ms;
  uint32_t format;
} xe_xmp_song;

/* One allocation, not changed once it is in a library. The songs' handles
 * follow each other from first_song on. */
typedef struct xe_xmp_playlist {
  uint32_t handle;
  uint32_t first_song;
  uint32_t count;
  uint32_t *shuffled;
  xe_xmp_song *songs;
} xe_xmp_playlist;

static INLINE xe_xmp_playlist *xe_xmp_playlist_new(size_t count) {
  xe_xmp_playlist *list;
  const size_t each = sizeof(xe_xmp_song) + sizeof(uint32_t);
  if (count > ((size_t)-1 - sizeof(*list)) / each) return NULL;
  list = (xe_xmp_playlist *)calloc(1, sizeof(*list) + count * each);
  if (!list) return NULL;
  list->count = (uint32_t)count;
  list->songs = (xe_xmp_song *)(list + 1);
  list->shuffled = (uint32_t *)(list->songs + count);
  return list;
}

static INLINE void xe_xmp_playlist_free(xe_xmp_playlist *list) { free(list); }

/* At most @units of a text of the title's, its end among them. */
static INLINE void xe_xmp_text(uint16_t *out, uint32_t units,
    const void *text, uint32_t readable) {
  uint32_t i;
  for (i = 0; text && i + 1 < units && i < readable; ++i) {
    memcpy(&out[i], (const uint8_t *)text + i * 2u, 2);
    if (!out[i]) return;
  }
  out[i] = 0;
}

static INLINE void xe_xmp_playlist_shuffle(xe_xmp_playlist *list,
    uint32_t seed) {
  uint32_t i, other, moved, state = seed ? seed : 1;
  for (i = 0; i < list->count; ++i) list->shuffled[i] = i;
  for (i = list->count; i > 1; --i) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    other = state % i;
    moved = list->shuffled[i - 1];
    list->shuffled[i - 1] = list->shuffled[other];
    list->shuffled[other] = moved;
  }
}

/* The song @step (1 or -1) from @song in the order it is played in, going
 * round; the first one for no song. 0 for an empty list or a song that is
 * not in it. @wrapped says whether it went round. */
static INLINE uint32_t xe_xmp_playlist_step(const xe_xmp_playlist *list,
    uint32_t song, int step, int shuffle, int *wrapped) {
  uint32_t at = song - list->first_song, next;
  *wrapped = 0;
  if (!list->count) return 0;
  if (!song) {
    next = 0;
  } else {
    if (at >= list->count) return 0;
    if (shuffle) {
      uint32_t i = 0;
      while (list->shuffled[i] != at) ++i;
      at = i;
    }
    if (step > 0) {
      *wrapped = at + 1 == list->count;
      next = *wrapped ? 0 : at + 1;
    } else {
      *wrapped = !at;
      next = at ? at - 1 : list->count - 1;
    }
  }
  return list->first_song + (shuffle ? list->shuffled[next] : next);
}

/* The library: slots that are never freed while it is there, each counting
 * who looks at its playlist. The library's own count is given back when the
 * playlist is removed; who gives back the last one frees it. */
#define XE_XMP_SLOTS 16

typedef struct xe_xmp_slot {
  retro_atomic_int_t refs;   /* 0: free, -1: being filled or emptied */
  retro_atomic_int_t listed;
  xe_xmp_playlist *list;
} xe_xmp_slot;

typedef struct xe_xmp_slots {
  xe_xmp_slot slot[XE_XMP_SLOTS];
  retro_atomic_ptr_t next;
} xe_xmp_slots;

typedef struct xe_xmp_library {
  xe_xmp_slots first;
  retro_atomic_int_t next_playlist;
  retro_atomic_int_t next_song;
} xe_xmp_library;

static INLINE void xe_xmp_slots_init(xe_xmp_slots *slots) {
  unsigned i;
  for (i = 0; i < XE_XMP_SLOTS; ++i) {
    retro_atomic_int_init(&slots->slot[i].refs, 0);
    retro_atomic_int_init(&slots->slot[i].listed, 0);
    slots->slot[i].list = NULL;
  }
  retro_atomic_ptr_init(&slots->next, NULL);
}

static INLINE void xe_xmp_library_init(xe_xmp_library *library) {
  xe_xmp_slots_init(&library->first);
  retro_atomic_int_init(&library->next_playlist, 1);
  retro_atomic_int_init(&library->next_song, 1);
}

/* With nobody left to look. */
static INLINE void xe_xmp_library_free(xe_xmp_library *library) {
  xe_xmp_slots *slots = &library->first, *next;
  unsigned i;
  while (slots) {
    for (i = 0; i < XE_XMP_SLOTS; ++i) xe_xmp_playlist_free(slots->slot[i].list);
    next = (xe_xmp_slots *)retro_atomic_load_acquire_ptr(&slots->next);
    if (slots != &library->first) free(slots);
    slots = next;
  }
  xe_xmp_library_init(library);
}

/* Takes @list and gives its handle and its first song's, or 0 and leaves it. */
static INLINE uint32_t xe_xmp_library_add(xe_xmp_library *library,
    xe_xmp_playlist *list, uint32_t *first_song) {
  xe_xmp_slots *slots = &library->first, *next;
  uint32_t handle;
  unsigned i;
  for (;;) {
    for (i = 0; i < XE_XMP_SLOTS; ++i) {
      xe_xmp_slot *slot = &slots->slot[i];
      if (retro_atomic_load_acquire_int(&slot->refs) ||
          !retro_atomic_cas_int(&slot->refs, 0, -1))
        continue;
      handle = (uint32_t)retro_atomic_fetch_add_int(&library->next_playlist, 1);
      list->handle = handle;
      list->first_song = (uint32_t)retro_atomic_fetch_add_int(
          &library->next_song, (int)list->count);
      *first_song = list->first_song;
      slot->list = list;
      retro_atomic_store_release_int(&slot->listed, 1);
      retro_atomic_store_release_int(&slot->refs, 1);
      return handle;
    }
    next = (xe_xmp_slots *)retro_atomic_load_acquire_ptr(&slots->next);
    if (!next) {
      next = (xe_xmp_slots *)malloc(sizeof(*next));
      if (!next) return 0;
      xe_xmp_slots_init(next);
      if (!retro_atomic_cas_ptr(&slots->next, NULL, next)) {
        free(next);
        next = (xe_xmp_slots *)retro_atomic_load_acquire_ptr(&slots->next);
      }
    }
    slots = next;
  }
}

static INLINE void xe_xmp_release(xe_xmp_slot *slot) {
  for (;;) {
    int refs = retro_atomic_load_acquire_int(&slot->refs);
    if (refs > 1) {
      if (retro_atomic_cas_int(&slot->refs, refs, refs - 1)) return;
    } else if (retro_atomic_cas_int(&slot->refs, 1, -1)) {
      xe_xmp_playlist_free(slot->list);
      slot->list = NULL;
      retro_atomic_store_release_int(&slot->refs, 0);
      return;
    }
  }
}

/* The slot of the playlist @handle, or for handle 0 of the one with @song,
 * to be given back with xe_xmp_release. NULL when there is none. */
static INLINE xe_xmp_slot *xe_xmp_library_find(xe_xmp_library *library,
    uint32_t handle, uint32_t song) {
  xe_xmp_slots *slots = &library->first;
  unsigned i;
  while (slots) {
    for (i = 0; i < XE_XMP_SLOTS; ++i) {
      xe_xmp_slot *slot = &slots->slot[i];
      int refs = retro_atomic_load_acquire_int(&slot->refs);
      while (refs > 0 && !retro_atomic_cas_int(&slot->refs, refs, refs + 1))
        refs = retro_atomic_load_acquire_int(&slot->refs);
      if (refs <= 0) continue;
      if (retro_atomic_load_acquire_int(&slot->listed) &&
          (handle ? slot->list->handle == handle
                  : song - slot->list->first_song < slot->list->count))
        return slot;
      xe_xmp_release(slot);
    }
    slots = (xe_xmp_slots *)retro_atomic_load_acquire_ptr(&slots->next);
  }
  return NULL;
}

/* No longer found; gone when nobody looks at it. Of a slot that was found. */
static INLINE int xe_xmp_library_remove(xe_xmp_slot *slot) {
  if (!retro_atomic_cas_int(&slot->listed, 1, 0)) return 0;
  xe_xmp_release(slot);
  return 1;
}

/* What is on, in one word: the song, a number for each time one was asked
 * for or stopped, whether the worker has a file open, and the state. All
 * that changes it says which number it means, so nothing done for a song
 * that was replaced or stopped touches the one after it. */
enum {
  XE_XMP_IDLE = 0,
  XE_XMP_PLAYING = 1,
  XE_XMP_PAUSED = 2,
  XE_XMP_STARTING = 3 /* asked for; idle to the title until it plays */
};
#define XE_XMP_BUSY 4u
#define XE_XMP_HOLD 8u  /* paused before it started */
#define XE_XMP_TURN 16u /* the lowest bit of the number */

typedef struct xe_xmp_control {
  retro_atomic_64_t word;
  retro_atomic_int_t taken; /* the turn of the file that is open */
} xe_xmp_control;

static INLINE void xe_xmp_control_init(xe_xmp_control *control) {
  retro_atomic_64_init(&control->word, 0);
  retro_atomic_int_init(&control->taken, 0);
}
static INLINE uint64_t xe_xmp_word(xe_xmp_control *control) {
  return (uint64_t)retro_atomic_load_acquire_64(&control->word);
}
static INLINE uint32_t xe_xmp_word_song(uint64_t word) {
  return (uint32_t)(word >> 32);
}
static INLINE uint32_t xe_xmp_word_turn(uint64_t word) {
  return (uint32_t)word & ~(XE_XMP_TURN - 1);
}
static INLINE unsigned xe_xmp_word_state(uint64_t word) {
  return (unsigned)word & 3;
}
static INLINE int xe_xmp_change(xe_xmp_control *control, uint64_t from,
    uint32_t song, uint32_t low) {
  return retro_atomic_cas_64(&control->word, (int64_t)from,
                             (int64_t)((uint64_t)song << 32 | low));
}

/* The state as the title is told it. */
static INLINE unsigned xe_xmp_state(xe_xmp_control *control) {
  unsigned state = xe_xmp_word_state(xe_xmp_word(control));
  return state == XE_XMP_STARTING ? XE_XMP_IDLE : state;
}
/* The song that is on or about to be, or 0. */
static INLINE uint32_t xe_xmp_current(xe_xmp_control *control) {
  uint64_t word = xe_xmp_word(control);
  return xe_xmp_word_state(word) ? xe_xmp_word_song(word) : 0;
}
/* The same, or the last one when nothing is. */
static INLINE uint32_t xe_xmp_last(xe_xmp_control *control) {
  return xe_xmp_word_song(xe_xmp_word(control));
}

static INLINE void xe_xmp_start(xe_xmp_control *control, uint32_t song) {
  uint64_t word;
  do {
    word = xe_xmp_word(control);
  } while (!xe_xmp_change(control, word, song,
      (xe_xmp_word_turn(word) + XE_XMP_TURN) | ((uint32_t)word & XE_XMP_BUSY) |
      XE_XMP_STARTING));
}

/* Stops what is on; for a @count, only one of so many songs from @first on.
 * The state it was in. */
static INLINE unsigned xe_xmp_stop(xe_xmp_control *control, uint32_t first,
    uint32_t count) {
  uint64_t word;
  do {
    word = xe_xmp_word(control);
    if (!xe_xmp_word_state(word) ||
        (count && xe_xmp_word_song(word) - first >= count))
      return XE_XMP_IDLE;
  } while (!xe_xmp_change(control, word, xe_xmp_word_song(word),
      (xe_xmp_word_turn(word) + XE_XMP_TURN) | ((uint32_t)word & XE_XMP_BUSY)));
  return xe_xmp_word_state(word);
}

/* The title's pause and its end. Whether the state is another one; a song
 * that is still starting starts paused, so a pause between two songs holds. */
static INLINE int xe_xmp_pause(xe_xmp_control *control, int pause) {
  uint64_t word;
  uint32_t low;
  int changed;
  do {
    word = xe_xmp_word(control);
    low = (uint32_t)word;
    changed = (low & 3) == (pause ? XE_XMP_PLAYING : XE_XMP_PAUSED);
    if (changed)
      low = (low & ~3u) | (pause ? XE_XMP_PAUSED : XE_XMP_PLAYING);
    else if ((low & 3) == XE_XMP_STARTING)
      low = pause ? low | XE_XMP_HOLD : low & ~XE_XMP_HOLD;
    else
      return 0;
  } while (!xe_xmp_change(control, word, xe_xmp_word_song(word), low));
  return changed;
}

/* The worker's: a song that was asked for, or 0. It is open from here to
 * xe_xmp_done. */
static INLINE uint32_t xe_xmp_take(xe_xmp_control *control, uint32_t *turn) {
  uint64_t word;
  do {
    word = xe_xmp_word(control);
    if (xe_xmp_word_state(word) != XE_XMP_STARTING) return 0;
    *turn = xe_xmp_word_turn(word);
    retro_atomic_store_release_int(&control->taken, (int)*turn);
  } while (!xe_xmp_change(control, word, xe_xmp_word_song(word),
      (uint32_t)word | XE_XMP_BUSY));
  return xe_xmp_word_song(word);
}

/* The state of the worker's turn, idle once it is over. */
static INLINE unsigned xe_xmp_turn_state(xe_xmp_control *control,
    uint32_t turn) {
  uint64_t word = xe_xmp_word(control);
  return xe_xmp_word_turn(word) == turn ? xe_xmp_word_state(word) : XE_XMP_IDLE;
}

static INLINE void xe_xmp_done(xe_xmp_control *control) {
  uint64_t word;
  do {
    word = xe_xmp_word(control);
  } while (!xe_xmp_change(control, word, xe_xmp_word_song(word),
      (uint32_t)word & ~XE_XMP_BUSY));
}

/* The song can be heard: the state it is in now, or idle when the turn is
 * over. */
static INLINE unsigned xe_xmp_begin(xe_xmp_control *control, uint32_t turn) {
  uint64_t word;
  unsigned state;
  do {
    word = xe_xmp_word(control);
    if (xe_xmp_word_turn(word) != turn ||
        xe_xmp_word_state(word) != XE_XMP_STARTING)
      return XE_XMP_IDLE;
    state = (uint32_t)word & XE_XMP_HOLD ? XE_XMP_PAUSED : XE_XMP_PLAYING;
  } while (!xe_xmp_change(control, word, xe_xmp_word_song(word),
      ((uint32_t)word & ~(XE_XMP_HOLD | 3u)) | state));
  return state;
}

/* The turn came to its end by itself, and the song @next follows, or none
 * for 0. 1 when it did, 0 when the title asked for something else or was
 * never told it plays, and -1 when it is paused, which is not left. One that
 * @failed ends anyway. */
static INLINE int xe_xmp_finish(xe_xmp_control *control, uint32_t turn,
    uint32_t next, int failed) {
  uint64_t word;
  uint32_t low;
  do {
    word = xe_xmp_word(control);
    low = (uint32_t)word;
    if (xe_xmp_word_turn(word) != turn || !(low & 3)) return 0;
    if ((low & 3) == XE_XMP_PAUSED && !failed) return -1;
  } while (!xe_xmp_change(control, word, next ? next : xe_xmp_word_song(word),
      next ? (turn + XE_XMP_TURN) | (low & XE_XMP_BUSY) | XE_XMP_STARTING
           : low & ~(XE_XMP_HOLD | 3u)));
  return (low & 3) != XE_XMP_STARTING;
}

/* Whether a file is open, and of which turn. */
static INLINE int xe_xmp_open(xe_xmp_control *control, uint32_t *turn) {
  if (!((uint32_t)xe_xmp_word(control) & XE_XMP_BUSY)) return 0;
  *turn = (uint32_t)retro_atomic_load_acquire_int(&control->taken);
  return 1;
}

#endif
