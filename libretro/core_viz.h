/* The guest's visibility queries (VIZ_QUERY): the console's own conditional
 * rendering. The scan converter tracks 64 of them. What is drawn between the
 * begin and the end of one says whether any of it could be seen, and draws
 * with the query's token are left out when none could.
 *
 * The host measures with its occlusion queries, in segments, as one of those
 * cannot go over the end of a command list or render pass. Until an answer is
 * back, the GPU itself decides on the draw by the segment's result (the
 * predicate). Whatever was not measured for any reason counts as seen, and
 * nothing here ever has to wait: a draw nobody can decide on is drawn.
 *
 * One thread, the GPU's, uses all of it. */
#ifndef XE_CORE_VIZ_H
#define XE_CORE_VIZ_H

#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_VIZ_QUERIES 64

/* A query, and which use of it. No use has the number 0. */
typedef struct xe_viz_handle {
  uint32_t id;
  uint64_t generation;
} xe_viz_handle;

enum xe_viz_flags {
  XE_VIZ_ACTIVE = 1 << 0,   /* begun and not ended */
  XE_VIZ_PENDING = 1 << 1,  /* no answer yet */
  XE_VIZ_SEEN = 1 << 2,     /* the answer, or a segment's so far */
  XE_VIZ_UNSURE = 1 << 3,   /* some of it was not measured */
  XE_VIZ_ARMED = 1 << 4,    /* the predicate has all that was measured */
  XE_VIZ_BLOCKED = 1 << 5   /* the predicate cannot have all of it */
};

typedef struct xe_viz_query {
  uint64_t generation;
  uint32_t segments; /* closed ones the host has not answered */
  uint32_t flags;
} xe_viz_query;

typedef struct xe_viz {
  xe_viz_query queries[XE_VIZ_QUERIES];
  /* What the draw being issued is decided by, if the GPU does. */
  xe_viz_handle predicate;
  /* Segments of any query the host has not answered. */
  uint32_t outstanding;
  bool enabled;
} xe_viz;

enum xe_viz_verdict { XE_VIZ_SKIP, XE_VIZ_DRAW, XE_VIZ_PREDICATE };

/* Of a draw's token: the query to go by, or none. */
static INLINE bool xe_viz_token(uint32_t token, uint32_t *id) {
  *id = token & 0x3F;
  return (token & 0x100) != 0;
}

static INLINE xe_viz_handle xe_viz_none(void) {
  xe_viz_handle handle;
  handle.id = 0;
  handle.generation = 0;
  return handle;
}

static INLINE bool xe_viz_is(const xe_viz *viz, xe_viz_handle handle) {
  return handle.generation &&
         viz->queries[handle.id].generation == handle.generation;
}

/* Forgets every query. No segment may be left at the host. */
static INLINE void xe_viz_reset(xe_viz *viz) {
  uint32_t i;
  memset(viz, 0, sizeof(*viz));
  for (i = 0; i < XE_VIZ_QUERIES; ++i) viz->queries[i].flags = XE_VIZ_SEEN;
}

/* Between draws. True if it changed, and then every answer is gone: one from
 * before says nothing about now. Segments still at the host find a use of
 * their query that is not theirs. */
static INLINE bool xe_viz_enable(xe_viz *viz, bool enabled) {
  uint32_t i;
  if (viz->enabled == enabled) return false;
  viz->enabled = enabled;
  viz->predicate = xe_viz_none();
  for (i = 0; i < XE_VIZ_QUERIES; ++i) {
    ++viz->queries[i].generation;
    viz->queries[i].segments = 0;
    viz->queries[i].flags = XE_VIZ_SEEN;
  }
  return true;
}

static INLINE void xe_viz_begin(xe_viz *viz, uint32_t id) {
  xe_viz_query *query = &viz->queries[id];
  ++query->generation;
  query->segments = 0;
  query->flags = XE_VIZ_ACTIVE | XE_VIZ_PENDING;
}

static INLINE void xe_viz_settle(xe_viz_query *query) {
  if (!(query->flags & XE_VIZ_PENDING) || (query->flags & XE_VIZ_ACTIVE)) return;
  if (query->flags & XE_VIZ_UNSURE)
    query->flags |= XE_VIZ_SEEN;
  else if (query->segments)
    return;
  query->flags &= ~(uint32_t)XE_VIZ_PENDING;
}

/* After its segment, if it had one open, was closed. */
static INLINE void xe_viz_end(xe_viz *viz, uint32_t id) {
  viz->queries[id].flags &= ~(uint32_t)XE_VIZ_ACTIVE;
  xe_viz_settle(&viz->queries[id]);
}

/* The use of the query a draw made now counts for, if any. */
static INLINE xe_viz_handle xe_viz_measuring(const xe_viz *viz, uint32_t id) {
  xe_viz_handle handle;
  if (!viz->enabled || !(viz->queries[id].flags & XE_VIZ_ACTIVE))
    return xe_viz_none();
  handle.id = id;
  handle.generation = viz->queries[id].generation;
  return handle;
}

/* A draw that counts for the query; @segment is what the open segment
 * measures, or none if the draw did not get into it. */
static INLINE void xe_viz_survey(xe_viz *viz, uint32_t id,
    xe_viz_handle segment) {
  xe_viz_query *query = &viz->queries[id];
  if (!(query->flags & XE_VIZ_ACTIVE)) return;
  if (segment.id != id || !xe_viz_is(viz, segment))
    query->flags |= XE_VIZ_UNSURE;
}

/* What was to be measured was not, or got lost. */
static INLINE void xe_viz_lost(xe_viz *viz, xe_viz_handle handle) {
  if (xe_viz_is(viz, handle)) viz->queries[handle.id].flags |= XE_VIZ_UNSURE;
}

/* A segment was closed and its result is on its way. */
static INLINE void xe_viz_closed(xe_viz *viz, xe_viz_handle handle) {
  ++viz->outstanding;
  if (xe_viz_is(viz, handle)) ++viz->queries[handle.id].segments;
}

/* As a segment closes: whether its result is to be the query's predicate.
 * @possible is whether the host has them. Only one segment's result can be,
 * so with a second one the predicate has not seen all and is off. */
static INLINE bool xe_viz_arm(xe_viz *viz, xe_viz_handle handle,
    bool possible) {
  xe_viz_query *query = &viz->queries[handle.id];
  if (!xe_viz_is(viz, handle)) return false;
  if (possible && !(query->flags & (XE_VIZ_ARMED | XE_VIZ_BLOCKED))) {
    query->flags |= XE_VIZ_ARMED;
    return true;
  }
  query->flags = (query->flags & ~(uint32_t)XE_VIZ_ARMED) | XE_VIZ_BLOCKED;
  return false;
}

/* The host's answer for a closed segment. */
static INLINE void xe_viz_answer(xe_viz *viz, xe_viz_handle handle,
    bool seen) {
  xe_viz_query *query = &viz->queries[handle.id];
  if (viz->outstanding) --viz->outstanding;
  if (!xe_viz_is(viz, handle)) return;
  if (query->segments) --query->segments;
  if (seen) query->flags |= XE_VIZ_SEEN;
  xe_viz_settle(query);
}

/* Whether answers the host has by now are worth taking before the verdict. */
static INLINE bool xe_viz_undecided(const xe_viz *viz, uint32_t id) {
  return viz->enabled && (viz->queries[id].flags & XE_VIZ_PENDING) != 0;
}

/* What becomes of a draw that goes by the query. With XE_VIZ_PREDICATE,
 * viz->predicate is what it is drawn under. */
static INLINE int xe_viz_decide(xe_viz *viz, uint32_t id) {
  const xe_viz_query *query = &viz->queries[id];
  viz->predicate = xe_viz_none();
  if (!viz->enabled) return XE_VIZ_DRAW;
  if (!(query->flags & XE_VIZ_PENDING))
    return (query->flags & XE_VIZ_SEEN) ? XE_VIZ_DRAW : XE_VIZ_SKIP;
  /* Seen already in one part of it, or more of it to come. */
  if (!(query->flags & XE_VIZ_ARMED) ||
      (query->flags & (XE_VIZ_SEEN | XE_VIZ_UNSURE | XE_VIZ_ACTIVE)))
    return XE_VIZ_DRAW;
  viz->predicate.id = id;
  viz->predicate.generation = query->generation;
  return XE_VIZ_PREDICATE;
}

#endif
