/* For code that a game writes while it runs: the blocks it was written in,
 * which functions were compiled from which memory, and what was written while
 * others were being compiled. Ranges are of 64-bit keys, the ends not
 * included. No locking. */
#ifndef XE_CORE_CODE_RANGES_H
#define XE_CORE_CODE_RANGES_H

#include "libretro/core_fifo.h"

/* -- The blocks, which never overlap, in one array by where they start. */

typedef struct xe_code_span {
  uint64_t start, end;
} xe_code_span;

/* Zeroes are none. */
typedef struct xe_code_spans {
  xe_code_span *spans;
  uint32_t count;
  uint32_t capacity;
} xe_code_spans;

/* How many start at @key or before it. */
static INLINE uint32_t xe_code_spans_until_(const xe_code_spans *s,
    uint64_t key) {
  uint32_t low = 0, high = s->count;
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2;
    if (s->spans[middle].start <= key)
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}

/* The end of the one @key is in, or 0. */
static INLINE uint64_t xe_code_spans_end(const xe_code_spans *s,
    uint64_t key) {
  const uint32_t until = xe_code_spans_until_(s, key);
  return until && key < s->spans[until - 1].end ? s->spans[until - 1].end : 0;
}

/* They stay as they were written, for one must not end at what was written
 * right behind it. One that is written over is no more, but for a single
 * instruction of it other than its first. False without memory. */
static INLINE bool xe_code_spans_write(xe_code_spans *s, uint64_t start,
    uint64_t end) {
  uint32_t first, last;
  if (end <= start) return true;
  first = xe_code_spans_until_(s, start);
  if (first && s->spans[first - 1].start == start) {
    --first;
  } else if (first && s->spans[first - 1].end > start) {
    if (end - start == 4 && s->spans[first - 1].end >= end) return true;
    --first;
  }
  for (last = first; last < s->count && s->spans[last].start < end;) ++last;
  if (last == first) {
    if (s->count == s->capacity) {
      const uint32_t capacity = s->capacity ? s->capacity * 2 : 256;
      xe_code_span *spans;
      if (s->capacity >= 0x4000000u) return false;
      spans = (xe_code_span *)realloc(s->spans,
          (size_t)capacity * sizeof(*spans));
      if (!spans) return false;
      s->spans = spans;
      s->capacity = capacity;
    }
    memmove(&s->spans[first + 1], &s->spans[first],
        (size_t)(s->count - first) * sizeof(*s->spans));
    ++s->count;
  } else if (last - first > 1) {
    memmove(&s->spans[first + 1], &s->spans[last],
        (size_t)(s->count - last) * sizeof(*s->spans));
    s->count -= last - first - 1;
  }
  s->spans[first].start = start;
  s->spans[first].end = end;
  return true;
}

static INLINE void xe_code_spans_free(xe_code_spans *s) {
  free(s->spans);
  memset(s, 0, sizeof(*s));
}

/* -- What functions were compiled from, in pieces that each lie in one page
 * of 4 KB, found by that page. */

#define XE_CODE_PIECE_CHAINS 1024

typedef struct xe_code_piece {
  uint64_t start, end;
  uint32_t function;
  uint32_t next; /* index + 1, in its chain or of the free ones */
} xe_code_piece;

/* Zeroes are none. */
typedef struct xe_code_pieces {
  xe_code_piece *pieces;
  uint32_t used; /* that were ever given out */
  uint32_t capacity;
  uint32_t count;
  uint32_t free_piece;                  /* index + 1 */
  uint32_t chains[XE_CODE_PIECE_CHAINS]; /* index + 1 */
} xe_code_pieces;

static INLINE uint32_t *xe_code_pieces_chain_(xe_code_pieces *p,
    uint64_t key) {
  const uint32_t page = (uint32_t)(key >> 12);
  return &p->chains[(page ^ (page >> 10)) % XE_CODE_PIECE_CHAINS];
}

/* One of the same function that starts there grows to it instead. False
 * without memory. */
static INLINE bool xe_code_pieces_add(xe_code_pieces *p, uint64_t start,
    uint64_t end, uint32_t function) {
  uint32_t *chain = xe_code_pieces_chain_(p, start);
  uint32_t at;
  xe_code_piece *piece;
  for (at = *chain; at; at = piece->next) {
    piece = &p->pieces[at - 1];
    if (piece->start == start && piece->function == function) {
      if (piece->end < end) piece->end = end;
      return true;
    }
  }
  at = p->free_piece;
  if (at) {
    p->free_piece = p->pieces[at - 1].next;
  } else {
    if (p->used == p->capacity) {
      const uint32_t capacity = p->capacity ? p->capacity * 2 : 256;
      xe_code_piece *pieces;
      if (p->capacity >= 0x4000000u) return false;
      pieces = (xe_code_piece *)realloc(p->pieces,
          (size_t)capacity * sizeof(*pieces));
      if (!pieces) return false;
      p->pieces = pieces;
      p->capacity = capacity;
    }
    at = ++p->used;
  }
  piece = &p->pieces[at - 1];
  piece->start = start;
  piece->end = end;
  piece->function = function;
  piece->next = *chain;
  *chain = at;
  ++p->count;
  return true;
}

/* Takes out one that has something of the range, which lies in one page, and
 * gives its function. False if there is none. */
static INLINE bool xe_code_pieces_take(xe_code_pieces *p, uint64_t start,
    uint64_t end, uint32_t *function) {
  uint32_t *link = xe_code_pieces_chain_(p, start);
  while (*link) {
    const uint32_t at = *link;
    xe_code_piece *piece = &p->pieces[at - 1];
    if (piece->start < end && start < piece->end) {
      *function = piece->function;
      *link = piece->next;
      piece->next = p->free_piece;
      p->free_piece = at;
      --p->count;
      return true;
    }
    link = &piece->next;
  }
  return false;
}

static INLINE void xe_code_pieces_free(xe_code_pieces *p) {
  free(p->pieces);
  memset(p, 0, sizeof(*p));
}

/* -- A compile reads the code without the lock, and a write in the meantime
 * cannot find it. So what is written while there are any is kept until those
 * that began before it have ended, each to look for its own code there. Writes
 * are numbered from 1 upwards. */

typedef struct xe_code_write {
  uint64_t number;
  uint64_t start, end;
} xe_code_write;

typedef struct xe_code_compiles {
  xe_fifo began;  /* the last write before each, which never goes down */
  xe_fifo writes; /* xe_code_write */
  uint64_t lost;  /* the last write there was no memory to keep */
} xe_code_compiles;

static INLINE void xe_code_compiles_init(xe_code_compiles *c) {
  xe_fifo_init(&c->began, sizeof(uint64_t));
  xe_fifo_init(&c->writes, sizeof(xe_code_write));
  c->lost = 0;
}

static INLINE void xe_code_compiles_free(xe_code_compiles *c) {
  xe_fifo_free(&c->began);
  xe_fifo_free(&c->writes);
}

/* @written is the number of the last write. */
static INLINE void xe_code_compile_begin(xe_code_compiles *c,
    uint64_t written) {
  xe_fifo_push(&c->began, &written);
}

static INLINE void xe_code_compiles_write(xe_code_compiles *c,
    uint64_t number, uint64_t start, uint64_t end) {
  xe_code_write *last;
  xe_code_write write;
  if (!c->began.count) return;
  if (c->writes.count) {
    last = (xe_code_write *)xe_fifo_at(&c->writes, c->writes.count - 1);
    if (last->number == number && last->end == start) {
      last->end = end;
      return;
    }
  }
  write.number = number;
  write.start = start;
  write.end = end;
  if (!xe_fifo_push(&c->writes, &write)) c->lost = number;
}

/* Whether something of the range was written since the compile that began
 * after the write @began. @written is the number of the last write. */
static INLINE bool xe_code_compile_written(const xe_code_compiles *c,
    uint64_t began, uint64_t written, uint64_t start, uint64_t end) {
  uint32_t i;
  if (written == began) return false;
  /* Without memory to know, it is taken to be. */
  if (c->lost > began ||
      xe_fifo_find(&c->began, &began, sizeof(began)) == c->began.count)
    return true;
  for (i = c->writes.count; i--;) {
    const xe_code_write *write =
        (const xe_code_write *)xe_fifo_at(&c->writes, i);
    if (write->number <= began) break;
    if (write->start < end && start < write->end) return true;
  }
  return false;
}

static INLINE void xe_code_compile_end(xe_code_compiles *c, uint64_t began) {
  uint64_t oldest;
  xe_fifo_remove(&c->began, xe_fifo_find(&c->began, &began, sizeof(began)));
  oldest = c->began.count ? *(const uint64_t *)xe_fifo_at(&c->began, 0)
      : ~(uint64_t)0;
  while (c->writes.count &&
         ((const xe_code_write *)xe_fifo_at(&c->writes, 0))->number <= oldest)
    xe_fifo_pop(&c->writes, NULL);
}

#endif
