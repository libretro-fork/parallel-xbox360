/* libretro/core_content_request.h: what a request for a package does, over
 * every way to ask and what is there, and the roots one can be put under. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_content_request.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

#define D XE_CONTENT_DELETE
#define E XE_CONTENT_EMPTY
#define N XE_CONTENT_MAKE
#define M XE_CONTENT_MOUNT

/* By [flag][exists][root taken]: the steps, the disposition and the error. */
static const unsigned expected[6][2][2][3] = {
  {{{0, 0, 87}, {0, 0, 87}}, {{0, 0, 87}, {0, 0, 87}}},
  {{{N | M, 1, 0}, {N, 0, 52}}, {{0, 0, 183}, {0, 0, 183}}},
  {{{N | M, 1, 0}, {N, 0, 52}}, {{D | N | M, 1, 0}, {0, 0, 52}}},
  {{{0, 0, 3}, {0, 0, 3}}, {{M, 2, 0}, {0, 0, 183}}},
  {{{N | M, 1, 0}, {N, 0, 52}}, {{M, 2, 0}, {0, 0, 183}}},
  {{{0, 0, 3}, {0, 0, 3}}, {{E | M, 2, 0}, {0, 0, 183}}}
};

static int root(const char *name) {
  return xe_content_root_ok(name, strlen(name));
}

int main(void) {
  static const char refused[] = ":;<=>?@!\"#$%&'()*+,-./[\\]";
  unsigned flags, exists, taken, i;
  char name[4];

  for (flags = 0; flags < 16; ++flags)
    for (exists = 0; exists < 2; ++exists)
      for (taken = 0; taken < 2; ++taken) {
        const unsigned *want = expected[flags < 6 ? flags : 0][exists][taken];
        /* The other flags change none of it. */
        const xe_content_plan plan =
            xe_content_request(flags | 0x830u, (int)exists, (int)taken);
        if (plan.steps != want[0] || plan.disposition != want[1] ||
            plan.error != want[2]) {
          printf("FAIL: flags %u exists %u taken %u: %u %u %u\n", flags,
              exists, taken, plan.steps, plan.disposition, plan.error);
          ++failures;
        }
      }

  CHECK(root("save") && root("SAVE") && root("a b") && root("save_1"));
  CHECK(root("\\??\\save") && root("\\System??\\save"));
  CHECK(root("\\SYSTEM??\\s") && root("\xC3\xA9"));
  CHECK(!root("") && !root("\\??\\") && !root("\\System??\\"));
  CHECK(!root("\\Systen??\\save") && !root("\\??\\\\??\\save"));
  CHECK(!root("save:") && !root("save\\x") && !root("..") && !root("\\??"));
  for (i = 0; refused[i]; ++i) {
    name[0] = 'a';
    name[1] = refused[i];
    name[2] = 'b';
    name[3] = 0;
    CHECK(!root(name));
  }
  CHECK(!xe_content_root_ok("a\0b", 3));
  /* No further than its length. */
  CHECK(xe_content_root_ok("save:\\x", 4));

  if (failures) return 1;
  printf("PASS: every request for content, and the roots it can have\n");
  return 0;
}
