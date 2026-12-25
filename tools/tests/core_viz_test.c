/* The guest's visibility queries: what becomes of a draw that goes by one. */
#include "libretro/core_viz.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static xe_viz viz;

/* A query with one measured draw, closed; its segment. */
static xe_viz_handle survey(uint32_t id, bool host_predicates) {
  xe_viz_handle segment;
  xe_viz_begin(&viz, id);
  segment = xe_viz_measuring(&viz, id);
  CHECK(segment.id == id && segment.generation);
  xe_viz_survey(&viz, id, segment);
  CHECK(xe_viz_arm(&viz, segment, host_predicates) == host_predicates);
  xe_viz_closed(&viz, segment);
  xe_viz_end(&viz, id);
  return segment;
}

int main(void) {
  xe_viz_handle a, b;
  uint32_t id;

  CHECK(xe_viz_token(0x105, &id) && id == 5);
  CHECK(!xe_viz_token(0x005, &id));
  CHECK(xe_viz_token(0xFFFFFFFFu, &id) && id == 63);

  /* Off: all is drawn and nothing is measured. */
  xe_viz_reset(&viz);
  xe_viz_begin(&viz, 5);
  CHECK(!xe_viz_measuring(&viz, 5).generation);
  xe_viz_end(&viz, 5);
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_DRAW);
  CHECK(xe_viz_enable(&viz, true) && !xe_viz_enable(&viz, true));
  /* One never asked. */
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_DRAW && !xe_viz_undecided(&viz, 5));

  /* The GPU decides until the answer is there. */
  a = survey(5, true);
  CHECK(xe_viz_undecided(&viz, 5) && viz.outstanding == 1);
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_PREDICATE);
  CHECK(viz.predicate.id == 5 && viz.predicate.generation == a.generation);
  CHECK(xe_viz_decide(&viz, 6) == XE_VIZ_DRAW && !viz.predicate.generation);
  xe_viz_answer(&viz, a, false);
  CHECK(!viz.outstanding && !xe_viz_undecided(&viz, 5));
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_SKIP);
  xe_viz_answer(&viz, survey(5, true), true);
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_DRAW);

  /* A host that has no predicates draws rather than waits. */
  a = survey(5, false);
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_DRAW);
  xe_viz_answer(&viz, a, false);
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_SKIP);

  /* Nothing in it to be seen. */
  xe_viz_begin(&viz, 7);
  CHECK(xe_viz_decide(&viz, 7) == XE_VIZ_DRAW); /* more may come */
  xe_viz_end(&viz, 7);
  CHECK(xe_viz_decide(&viz, 7) == XE_VIZ_SKIP);

  /* A draw that was not measured counts as seen: no segment, one of another
   * query, one of an earlier use of the query. */
  b = survey(9, true);
  for (id = 0; id < 3; ++id) {
    xe_viz_begin(&viz, 8);
    a = xe_viz_measuring(&viz, 8);
    if (id == 2) --a.generation;
    xe_viz_survey(&viz, 8, id == 0 ? xe_viz_none() : id == 1 ? b : a);
    xe_viz_end(&viz, 8);
    CHECK(!xe_viz_undecided(&viz, 8) && xe_viz_decide(&viz, 8) == XE_VIZ_DRAW);
  }
  xe_viz_answer(&viz, b, true);

  /* Also with a hidden part that was, and its answer changes nothing. */
  xe_viz_begin(&viz, 8);
  a = xe_viz_measuring(&viz, 8);
  xe_viz_survey(&viz, 8, a);
  CHECK(xe_viz_arm(&viz, a, true));
  xe_viz_closed(&viz, a);
  xe_viz_lost(&viz, a);
  xe_viz_end(&viz, 8);
  xe_viz_answer(&viz, a, false);
  CHECK(xe_viz_decide(&viz, 8) == XE_VIZ_DRAW);

  /* Two segments: one predicate cannot stand for both. Any part seen will
   * do, and all have to be hidden. */
  for (id = 0; id < 4; ++id) {
    xe_viz_begin(&viz, 63);
    a = xe_viz_measuring(&viz, 63);
    xe_viz_survey(&viz, 63, a);
    CHECK(xe_viz_arm(&viz, a, true));
    xe_viz_closed(&viz, a);
    CHECK(xe_viz_decide(&viz, 63) == XE_VIZ_DRAW); /* still open */
    CHECK(!xe_viz_arm(&viz, a, true));
    xe_viz_closed(&viz, a);
    xe_viz_end(&viz, 63);
    CHECK(xe_viz_decide(&viz, 63) == XE_VIZ_DRAW);
    /* Nor does a third turn it on again. */
    CHECK(!xe_viz_arm(&viz, a, true));
    xe_viz_answer(&viz, a, (id & 1) != 0);
    CHECK(xe_viz_undecided(&viz, 63) && xe_viz_decide(&viz, 63) == XE_VIZ_DRAW);
    xe_viz_answer(&viz, a, (id & 2) != 0);
    CHECK(xe_viz_decide(&viz, 63) == (id ? XE_VIZ_DRAW : XE_VIZ_SKIP));
  }

  /* The answer of an earlier use does not count for this one. */
  a = survey(5, true);
  b = survey(5, true);
  CHECK(viz.outstanding == 2);
  xe_viz_answer(&viz, a, true);
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_PREDICATE);
  xe_viz_answer(&viz, b, false);
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_SKIP && !viz.outstanding);

  /* Off and on again: no answer survives, nor one on its way. */
  a = survey(6, true);
  CHECK(xe_viz_enable(&viz, false));
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_DRAW && xe_viz_decide(&viz, 6) == XE_VIZ_DRAW);
  CHECK(xe_viz_enable(&viz, true));
  CHECK(xe_viz_decide(&viz, 5) == XE_VIZ_DRAW);
  xe_viz_answer(&viz, a, false);
  CHECK(xe_viz_decide(&viz, 6) == XE_VIZ_DRAW && !viz.outstanding);
  puts("visibility queries: PASS");
  return 0;
}
