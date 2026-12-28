/* What user mode's 4 GB show of physical memory: which 64 KB pages of it have
 * views, whole or in 4 KB pieces, what each piece shows and allows, and which
 * physical pages report the next write through them. No locking. */
#ifndef XE_CORE_USER_PAGES_H
#define XE_CORE_USER_PAGES_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_USER_PAGES 0x10000u
#define XE_USER_PIECES_PER_PAGE 16u
#define XE_USER_PIECES (XE_USER_PAGES * XE_USER_PIECES_PER_PAGE)
#define XE_USER_PHYSICAL_PAGES 0x20000u /* of 4 KB */
#define XE_USER_NONE 0xFFFFFFFFu

/* Allocated as zeroes, of which the system gives memory only for the parts
 * that are written. */
typedef struct xe_user_pages {
  uint32_t mapped[XE_USER_PAGES / 32];
  uint32_t split[XE_USER_PAGES / 32];
  /* A bit for each piece of a split page that has a view. */
  uint16_t pieces[XE_USER_PAGES];
  uint32_t physical[XE_USER_PIECES]; /* the page a piece shows, + 1 */
  uint32_t first[XE_USER_PHYSICAL_PAGES]; /* piece that shows it, + 1 */
  uint32_t next[XE_USER_PIECES];          /* that shows the same, + 1 */
  uint8_t denied[XE_USER_PIECES]; /* accesses its entry denies, the user's */
  uint32_t watched[XE_USER_PHYSICAL_PAGES / 32];
} xe_user_pages;

/* Null without memory. */
static INLINE xe_user_pages *xe_user_pages_new(bool all_watched) {
  xe_user_pages *u = (xe_user_pages *)calloc(1, sizeof(*u));
  if (u && all_watched) memset(u->watched, 0xFF, sizeof(u->watched));
  return u;
}

static INLINE bool xe_user_page_is_mapped(const xe_user_pages *u,
    uint32_t page) {
  return (u->mapped[page / 32] >> (page % 32)) & 1;
}

static INLINE bool xe_user_page_is_split(const xe_user_pages *u,
    uint32_t page) {
  return (u->split[page / 32] >> (page % 32)) & 1;
}

static INLINE void xe_user_page_map(xe_user_pages *u, uint32_t page,
    bool split) {
  u->mapped[page / 32] |= (uint32_t)1 << (page % 32);
  if (split) u->split[page / 32] |= (uint32_t)1 << (page % 32);
}

/* From @page on, or XE_USER_NONE. */
static INLINE uint32_t xe_user_page_next_mapped(const xe_user_pages *u,
    uint32_t page) {
  while (page < XE_USER_PAGES) {
    if (!(page % 32) && !u->mapped[page / 32]) {
      page += 32;
      continue;
    }
    if (xe_user_page_is_mapped(u, page)) return page;
    ++page;
  }
  return XE_USER_NONE;
}

static INLINE bool xe_user_piece_has_view(const xe_user_pages *u,
    uint32_t piece) {
  return (u->pieces[piece / XE_USER_PIECES_PER_PAGE] >>
          (piece % XE_USER_PIECES_PER_PAGE)) & 1;
}

static INLINE void xe_user_piece_set_view(xe_user_pages *u, uint32_t piece) {
  u->pieces[piece / XE_USER_PIECES_PER_PAGE] |=
      (uint16_t)(1u << (piece % XE_USER_PIECES_PER_PAGE));
}

/* The physical page it shows, or XE_USER_NONE. */
static INLINE uint32_t xe_user_piece_physical(const xe_user_pages *u,
    uint32_t piece) {
  return u->physical[piece] - 1;
}

/* It shows that physical page from now on, and showed none. */
static INLINE void xe_user_piece_show(xe_user_pages *u, uint32_t piece,
    uint32_t physical_page) {
  u->physical[piece] = physical_page + 1;
  u->next[piece] = u->first[physical_page];
  u->first[physical_page] = piece + 1;
}

/* The pieces that show a physical page, up to XE_USER_NONE. */
static INLINE uint32_t xe_user_piece_first(const xe_user_pages *u,
    uint32_t physical_page) {
  return u->first[physical_page] - 1;
}

static INLINE uint32_t xe_user_piece_next(const xe_user_pages *u,
    uint32_t piece) {
  return u->next[piece] - 1;
}

/* It has no view any more, and its pieces show and deny nothing. */
static INLINE void xe_user_page_unmap(xe_user_pages *u, uint32_t page) {
  uint32_t piece = page * XE_USER_PIECES_PER_PAGE;
  const uint32_t end = piece + XE_USER_PIECES_PER_PAGE;
  for (; piece < end; ++piece) {
    uint32_t *link;
    if (u->denied[piece]) u->denied[piece] = 0;
    if (!u->physical[piece]) continue;
    link = &u->first[u->physical[piece] - 1];
    while (*link != piece + 1) link = &u->next[*link - 1];
    *link = u->next[piece];
    u->next[piece] = 0;
    u->physical[piece] = 0;
  }
  u->pieces[page] = 0;
  u->mapped[page / 32] &= ~((uint32_t)1 << (page % 32));
  u->split[page / 32] &= ~((uint32_t)1 << (page % 32));
}

static INLINE bool xe_user_write_is_watched(const xe_user_pages *u,
    uint32_t physical_page) {
  return (u->watched[physical_page / 32] >> (physical_page % 32)) & 1;
}

static INLINE void xe_user_write_watch(xe_user_pages *u,
    uint32_t physical_page, bool watch) {
  const uint32_t bit = (uint32_t)1 << (physical_page % 32);
  if (watch)
    u->watched[physical_page / 32] |= bit;
  else
    u->watched[physical_page / 32] &= ~bit;
}

#endif
