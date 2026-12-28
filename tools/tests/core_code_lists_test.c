/* core_address_map.h, core_code_ranges.h and core_user_pages.h against plain
 * lists of the same things. */
#include "libretro/core_address_map.h"
#include "libretro/core_code_ranges.h"
#include "libretro/core_user_pages.h"

#include <stdio.h>

#define CHECK(x)                                                     \
  do {                                                               \
    if (!(x)) {                                                      \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);           \
      exit(1);                                                       \
    }                                                                \
  } while (0)

static uint32_t random_state = 1;

static uint32_t next_random(uint32_t limit) {
  random_state = random_state * 1664525u + 1013904223u;
  return (random_state >> 8) % limit;
}

#define ADDRESSES 6000

static void addresses(void) {
  static xe_address_map map;
  static int things[2];
  static void *plain[ADDRESSES];
  uint32_t i, j, count = 0, cursor, seen;
  const xe_address_pair *pair;
  CHECK(!xe_address_map_find(&map, 0));
  xe_address_map_remove(&map, 0);
  for (i = 0; i < 400000; ++i) {
    /* Over and under the addresses' end, and 0 with them. */
    j = next_random((i / 50000) % 2 ? 300 : ADDRESSES);
    CHECK(xe_address_map_find(&map, (j - 100) * 4) == plain[j]);
    if (next_random(5) < ((i / 20000) % 2 ? 1u : 3u)) {
      count += !plain[j];
      plain[j] = &things[next_random(2)];
      CHECK(xe_address_map_set(&map, (j - 100) * 4, plain[j]));
    } else {
      count -= plain[j] != NULL;
      plain[j] = NULL;
      xe_address_map_remove(&map, (j - 100) * 4);
    }
    CHECK(map.count == count);
    if (i % 5000) continue;
    cursor = seen = 0;
    while ((pair = xe_address_map_next(&map, &cursor)) != NULL) {
      CHECK(plain[pair->address / 4 + 100 < ADDRESSES
          ? pair->address / 4 + 100 : pair->address / 4 + 100 - 0x40000000u]
          == pair->item);
      ++seen;
    }
    CHECK(seen == count);
  }
  xe_address_map_free(&map);
}

#define KEYS 4096

static void spans(void) {
  static xe_code_spans s;
  static uint32_t block[KEYS]; /* the span each key is in, by its number */
  static uint32_t ends[200001];
  uint32_t i, j, at, length, whose;
  for (i = 1; i <= 200000; ++i) {
    at = next_random(KEYS - 64);
    length = next_random(3) ? 1 : 1 + next_random(next_random(9) ? 8 : 64);
    whose = block[at];
    if (length == 1 && whose && at && block[at - 1] == whose) {
      /* An instruction of a block other than its first. */
    } else {
      for (j = at; j < at + length; ++j) {
        uint32_t k, gone = block[j];
        if (!gone) continue;
        for (k = j; k && block[k - 1] == gone;) --k;
        for (; k < KEYS && block[k] == gone; ++k) block[k] = 0;
      }
      for (j = at; j < at + length; ++j) block[j] = i;
      ends[i] = at + length;
    }
    CHECK(xe_code_spans_write(&s, 0x100000000ull + at * 4,
        0x100000000ull + (at + length) * 4));
    j = next_random(KEYS);
    CHECK(xe_code_spans_end(&s, 0x100000000ull + j * 4 + next_random(4)) ==
        (block[j] ? 0x100000000ull + ends[block[j]] * 4 : 0));
  }
  CHECK(!xe_code_spans_end(&s, 0) && !xe_code_spans_end(&s, ~(uint64_t)0));
  xe_code_spans_free(&s);
}

#define PIECES 3000

static void pieces(void) {
  static xe_code_pieces p;
  static struct { uint64_t start, end; uint32_t function; } plain[PIECES];
  uint32_t i, j, count = 0, function, taken;
  uint64_t start, end;
  for (i = 0; i < 200000; ++i) {
    const uint64_t page = (uint64_t)(next_random(2500) * 7) << 12;
    start = page + next_random(1024) * 4;
    end = start + 4 + next_random(64) * 4;
    if (end > page + 4096) end = page + 4096;
    if (count < PIECES && next_random(3)) {
      function = next_random(4) * 4;
      for (j = 0; j < count; ++j)
        if (plain[j].start == start && plain[j].function == function) break;
      if (j == count) {
        plain[count].start = start;
        plain[count].function = function;
        plain[count++].end = end;
      } else if (plain[j].end < end) {
        plain[j].end = end;
      }
      CHECK(xe_code_pieces_add(&p, start, end, function));
    } else {
      if (!next_random(3)) {
        start = page;
        end = page + 4096;
      }
      taken = 0;
      while (xe_code_pieces_take(&p, start, end, &function)) {
        for (j = 0; j < count; ++j)
          if (plain[j].start < end && start < plain[j].end &&
              plain[j].function == function) break;
        CHECK(j < count);
        plain[j] = plain[--count];
        ++taken;
      }
      for (j = 0; j < count; ++j)
        CHECK(plain[j].start >= end || start >= plain[j].end);
      CHECK(taken <= XE_CODE_PIECE_CHAINS * 4);
    }
    CHECK(p.count == count);
  }
  CHECK(p.used <= PIECES);
  xe_code_pieces_free(&p);
}

static void compiles(void) {
  static struct { uint64_t start, end; } written[100001];
  static uint64_t began[12], own[12];
  xe_code_compiles c;
  uint64_t number = 0, at;
  uint32_t i, j;
  xe_code_compiles_init(&c);
  for (i = 0; i < 12; ++i) began[i] = ~(uint64_t)0;
  for (i = 0; i < 300000; ++i) {
    j = next_random(12);
    if (number < 100000 && next_random(3) == 0) {
      const uint64_t start = next_random(4000);
      ++number;
      written[number].start = start;
      written[number].end = start + 2 + next_random(40);
      /* In two parts, as over the end of a page. */
      xe_code_compiles_write(&c, number, start, start + 1);
      xe_code_compiles_write(&c, number, start + 1, written[number].end);
    } else if (began[j] == ~(uint64_t)0) {
      began[j] = number;
      own[j] = next_random(4000);
      xe_code_compile_begin(&c, number);
    } else if (!next_random(4)) {
      bool changed = false;
      for (at = began[j] + 1; at <= number; ++at)
        changed = changed || (written[at].start < own[j] + 20 &&
                              own[j] < written[at].end);
      CHECK(xe_code_compile_written(&c, began[j], number, own[j],
          own[j] + 20) == changed);
      xe_code_compile_end(&c, began[j]);
      began[j] = ~(uint64_t)0;
    }
  }
  for (j = 0; j < 12; ++j)
    if (began[j] != ~(uint64_t)0) xe_code_compile_end(&c, began[j]);
  CHECK(!c.began.count && !c.writes.count);
  /* None is under way, so nothing is kept. */
  xe_code_compiles_write(&c, number + 1, 0, 8);
  CHECK(!c.writes.count);
  /* One that could not be noted, and a write that could not. */
  CHECK(xe_code_compile_written(&c, number, number + 1, 100, 104));
  CHECK(!xe_code_compile_written(&c, number, number, 100, 104));
  xe_code_compile_begin(&c, number);
  CHECK(!xe_code_compile_written(&c, number, number + 1, 100, 104));
  c.lost = number + 1;
  CHECK(xe_code_compile_written(&c, number, number + 1, 100, 104));
  xe_code_compiles_free(&c);
}

#define SEEN_PAGES 300

static void user_pages(void) {
  static uint32_t shows[SEEN_PAGES * XE_USER_PIECES_PER_PAGE];
  static uint8_t mapped[SEEN_PAGES], has[SEEN_PAGES * XE_USER_PIECES_PER_PAGE];
  xe_user_pages *u = xe_user_pages_new(true);
  uint32_t i, j, k, page, piece, physical, count;
  /* The last pages of the space, and few physical ones to share. */
  const uint32_t base = XE_USER_PAGES - SEEN_PAGES;
  CHECK(u && xe_user_write_is_watched(u, XE_USER_PHYSICAL_PAGES - 1));
  CHECK(xe_user_page_next_mapped(u, 0) == XE_USER_NONE);
  for (i = 0; i < 100000; ++i) {
    j = next_random(SEEN_PAGES);
    page = base + j;
    CHECK(xe_user_page_is_mapped(u, page) == (mapped[j] != 0));
    CHECK(xe_user_page_is_split(u, page) == (mapped[j] == 2));
    if (!mapped[j]) {
      mapped[j] = (uint8_t)(1 + next_random(2));
      xe_user_page_map(u, page, mapped[j] == 2);
      if (mapped[j] == 1) {
        physical = XE_USER_PHYSICAL_PAGES - 16 * (1 + next_random(20));
        for (k = 0; k < 16; ++k) {
          shows[j * 16 + k] = physical + k + 1;
          xe_user_piece_show(u, page * 16 + k, physical + k);
        }
      }
    } else if (mapped[j] == 2 && next_random(3)) {
      k = next_random(16);
      piece = page * 16 + k;
      CHECK(xe_user_piece_has_view(u, piece) == has[j * 16 + k]);
      if (!has[j * 16 + k]) {
        has[j * 16 + k] = 1;
        xe_user_piece_set_view(u, piece);
        u->denied[piece] = 1;
        if (next_random(4)) {
          physical = XE_USER_PHYSICAL_PAGES - 1 - next_random(320);
          shows[j * 16 + k] = physical + 1;
          xe_user_piece_show(u, piece, physical);
        }
      }
    } else if (!next_random(3)) {
      xe_user_page_unmap(u, page);
      mapped[j] = 0;
      for (k = 0; k < 16; ++k) {
        CHECK(!u->denied[page * 16 + k]);
        shows[j * 16 + k] = 0;
        has[j * 16 + k] = 0;
      }
    }
    k = next_random(SEEN_PAGES * 16);
    CHECK(xe_user_piece_physical(u, base * 16 + k) == shows[k] - 1);
    if (!(i % 16)) {
      physical = XE_USER_PHYSICAL_PAGES - 1 - next_random(320);
      count = 0;
      for (piece = xe_user_piece_first(u, physical); piece != XE_USER_NONE;
           piece = xe_user_piece_next(u, piece)) {
        CHECK(shows[piece - base * 16] == physical + 1);
        ++count;
      }
      for (k = 0; k < SEEN_PAGES * 16; ++k) count -= shows[k] == physical + 1;
      CHECK(!count);
      k = next_random(SEEN_PAGES);
      page = xe_user_page_next_mapped(u, base + k);
      while (k < SEEN_PAGES && !mapped[k]) ++k;
      CHECK(page == (k < SEEN_PAGES ? base + k : XE_USER_NONE));
      xe_user_write_watch(u, physical, false);
      CHECK(!xe_user_write_is_watched(u, physical));
      xe_user_write_watch(u, physical, true);
      CHECK(xe_user_write_is_watched(u, physical));
    }
  }
  free(u);
}

int main(void) {
  addresses();
  spans();
  pieces();
  compiles();
  user_pages();
  printf("PASS: addresses, written code and user pages as plain lists\n");
  return 0;
}
