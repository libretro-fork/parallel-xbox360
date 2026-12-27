/* core_shader_flow.h against following each write on its own, and the small
 * modules beside it: core_shader_fetch.h, core_wanted_names.h, core_hold.h. */
#include "libretro/core_shader_flow.h"

#include <stdio.h>

#include "libretro/core_hold.h"
#include "libretro/core_shader_fetch.h"
#include "libretro/core_wanted_names.h"

#define CHECK(x)                                                     \
  do {                                                               \
    if (!(x)) {                                                      \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);           \
      exit(1);                                                       \
    }                                                                \
  } while (0)

#define MOST 64

static uint32_t random_state = 1;

static uint32_t next_random(uint32_t limit) {
  random_state = random_state * 1664525u + 1013904223u;
  return (random_state >> 8) % limit;
}

static void put(uint32_t *words, uint32_t index, uint32_t low, uint32_t high) {
  uint32_t *pair = words + index / 2 * 3;
  if (index & 1) {
    pair[1] = (pair[1] & 0xFFFFu) | (low << 16);
    pair[2] = (low >> 16) | (high << 16);
  } else {
    pair[0] = low;
    pair[1] = (pair[1] & 0xFFFF0000u) | (high & 0xFFFFu);
  }
}

/* Where one of the elements written by @from may still be unfinished. */
static void visit(const uint32_t *opcodes, const uint32_t *lows,
    uint32_t count, uint32_t from, uint8_t bit, uint8_t *before,
    uint8_t *at_end) {
  uint32_t stack[MOST * 4], depth = 0, at = from, targets[2], n, j;
  unsigned char seen[MOST];
  memset(seen, 0, sizeof(seen));
  for (;;) {
    n = 0;
    switch (opcodes[at]) {
      case 2: *at_end |= bit; break;
      case 4: case 6: case 14: *at_end |= bit; targets[n++] = at + 1; break;
      case 7: case 8: case 9:
        targets[n++] = lows[at] & 0x1FFFu; targets[n++] = at + 1; break;
      case 11:
        targets[n++] = lows[at] & 0x1FFFu;
        if (!(lows[at] & 0x2000u)) targets[n++] = at + 1;
        break;
      case 10: case 12: break;
      default: targets[n++] = at + 1; break;
    }
    for (j = 0; j < n; ++j) {
      if (targets[j] >= count) { *at_end |= bit; continue; }
      if (seen[targets[j]]) continue;
      seen[targets[j]] = 1;
      before[targets[j]] |= bit;
      stack[depth++] = targets[j];
    }
    if (!depth) return;
    at = stack[--depth];
  }
}

static void exports(void) {
  uint32_t words[MOST / 2 * 3], opcodes[MOST], lows[MOST];
  uint8_t by[MOST], before[MOST], at_end, all;
  uint32_t round, i, bit, count, some = 0;
  for (round = 0; round < 60000; ++round) {
    xe_shader_flow flow;
    memset(&flow, 0, sizeof(flow));
    memset(words, 0, sizeof(words));
    memset(by, 0, sizeof(by));
    memset(before, 0, sizeof(before));
    at_end = all = 0;
    count = (1 + next_random(MOST / 2)) * 2;
    for (i = 0; i < count; ++i) {
      opcodes[i] = next_random(3) ? 1 : next_random(16);
      lows[i] = next_random(20) ? next_random(count + 2) : next_random(0x2000);
      lows[i] |= next_random(8) << 13;
      put(words, i, lows[i], opcodes[i] << 12 | next_random(0x1000));
      /* Only what executes instructions writes. */
      if (((opcodes[i] >= 1 && opcodes[i] <= 6) || opcodes[i] == 13 ||
           opcodes[i] == 14) && !next_random(4)) {
        bit = next_random(5);
        by[i] |= (uint8_t)(1u << bit);
        all |= by[i];
        xe_shader_flow_write_export(&flow, count, i, bit);
      }
    }
    for (i = 0; i < count; ++i)
      for (bit = 1; bit < 32; bit <<= 1)
        if ((by[i] | (opcodes[i] == 9 ? all : 0)) & bit)
          visit(opcodes, lows, count, i, (uint8_t)bit, before, &at_end);
    CHECK(xe_shader_flow_follow_exports(&flow, words, count / 2 * 3) == at_end);
    for (i = 0; i < count; ++i) {
      CHECK(xe_shader_flow_exports_by(&flow, i) == by[i]);
      CHECK(xe_shader_flow_exports_before(&flow, i) == before[i]);
      some += before[i] != 0;
    }
    CHECK(!xe_shader_flow_exports_before(&flow, count));
    xe_shader_flow_free(&flow);
  }
  CHECK(some > 100000);
}

static void unknown(void) {
  xe_shader_flow flow;
  uint32_t word = 0;
  memset(&flow, 0, sizeof(flow));
  CHECK(!xe_shader_flow_reentered(&flow, 0));
  xe_shader_flow_write_registers(&flow, 0, 1);
  xe_shader_flow_track_registers(&flow, 4);
  xe_shader_flow_write_registers(&flow, 3, 5);
  xe_shader_flow_write_registers(&flow, 4, 5);
  CHECK(flow.registers[3] == 5 && !xe_shader_flow_reentered(&flow, 3));
  xe_shader_flow_free(&flow);
  /* As without memory. */
  flow.registers_unknown = flow.exports_unknown = true;
  xe_shader_flow_write_registers(&flow, 0, 1);
  xe_shader_flow_write_export(&flow, 2, 0, 1);
  CHECK(xe_shader_flow_reentered(&flow, 7) == ~(uint64_t)0);
  CHECK(xe_shader_flow_exports_by(&flow, 0) == XE_SHADER_EXPORTS_ALL);
  CHECK(xe_shader_flow_exports_before(&flow, 0) == XE_SHADER_EXPORTS_ALL);
  CHECK(xe_shader_flow_follow_exports(&flow, &word, 1) == XE_SHADER_EXPORTS_ALL);
  xe_shader_flow_free(&flow);
}

static void fetches(void) {
  const uint32_t word = XE_FETCH_PUT(XE_FETCH_OPCODE, 17) |
      XE_FETCH_PUT(XE_FETCH_CONSTANT, 31) | XE_FETCH_PUT(XE_FETCH_DIMENSION, 3) |
      XE_FETCH_PUT(XE_FETCH_MIN, 2) | XE_FETCH_PUT(XE_FETCH_ANISO, 7) |
      XE_FETCH_PUT(XE_FETCH_GRADIENTS, 1);
  CHECK(XE_FETCH_GET(XE_FETCH_OPCODE, word) == 17);
  CHECK(XE_FETCH_GET(XE_FETCH_CONSTANT, word) == 31);
  CHECK(XE_FETCH_GET(XE_FETCH_DIMENSION, word) == 3);
  CHECK(!XE_FETCH_GET(XE_FETCH_MAG, word));
  CHECK(XE_FETCH_GET(XE_FETCH_MIN, word) == 2);
  CHECK(!XE_FETCH_GET(XE_FETCH_MIP, word));
  CHECK(XE_FETCH_GET(XE_FETCH_ANISO, word) == 7);
  CHECK(!XE_FETCH_GET(XE_FETCH_USED, word));
  CHECK(!XE_FETCH_GET(XE_FETCH_COMPUTED_LOD, word));
  CHECK(XE_FETCH_GET(XE_FETCH_GRADIENTS, word) == 1);
}

static void names(void) {
  static xe_wanted_names n;
  static char many[XE_WANTED_NAMES_MOST][8];
  static bool there[XE_WANTED_NAMES_MOST];
  bool a = false, b = false, again = false;
  char found[8];
  uint32_t i;
  xe_wanted_add(&n, "a", &a);
  xe_wanted_add(&n, "b", &b);
  xe_wanted_add(&n, "a", &again);
  strcpy(found, "b");
  xe_wanted_found(&n, found);
  xe_wanted_found(&n, found);
  xe_wanted_found(&n, "other");
  found[0] = 'x';
  CHECK(b && !a && !again && n.taken_count == 1 && !strcmp(n.taken[0], "b"));
  CHECK(xe_wanted_take(&n, "b") && n.taken_count == 1);
  CHECK(xe_wanted_take(&n, "mine") && xe_wanted_is_taken(&n, "mine"));
  CHECK(n.taken_count == 2 && !n.full);
  memset(&n, 0, sizeof(n));
  for (i = 0; i < XE_WANTED_NAMES_MOST; ++i) {
    sprintf(many[i], "%u", (unsigned)i);
    xe_wanted_add(&n, many[i], &there[i]);
    xe_wanted_found(&n, many[i]);
    CHECK(there[i] && n.taken_count == i + 1);
  }
  CHECK(!n.full && !xe_wanted_take(&n, "more"));
  xe_wanted_add(&n, "more", &a);
  CHECK(n.full);
}

static void holds(void) {
  xe_hold hold;
  xe_hold_init(&hold);
  xe_hold_take(&hold);
  xe_hold_take(&hold);
  CHECK(!xe_hold_let_go(&hold) && !xe_hold_let_go(&hold));
  CHECK(xe_hold_let_go(&hold));
}

int main(void) {
  exports();
  unknown();
  fetches();
  names();
  holds();
  printf("PASS: exports followed as one at a time, fetches, names, holds\n");
  return 0;
}
