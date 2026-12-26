/* The host's views of one texture by what they are for, of which most have one
 * or two. They are looked through, and only a texture with more than there is
 * room for here has memory of its own. */
#ifndef XE_CORE_VIEW_LIST_H
#define XE_CORE_VIEW_LIST_H

#include <stdlib.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_VIEWS_HERE 4

typedef struct xe_view {
  uint64_t handle;
  uint32_t key;
  uint32_t unused;
} xe_view;

/* Zeroes are an empty one. */
typedef struct xe_view_list {
  uint32_t count;
  uint32_t capacity; /* of more */
  xe_view *more;     /* all of them, once there are too many */
  xe_view here[XE_VIEWS_HERE];
} xe_view_list;

static INLINE const xe_view *xe_views(const xe_view_list *list) {
  return list->more ? list->more : list->here;
}

/* The one for the key, or null. */
static INLINE const xe_view *xe_view_find(const xe_view_list *list,
    uint32_t key) {
  const xe_view *views = xe_views(list);
  uint32_t i;
  for (i = 0; i < list->count; ++i) if (views[i].key == key) return &views[i];
  return NULL;
}

/* So that the next add cannot fail. */
static INLINE bool xe_view_reserve(xe_view_list *list) {
  uint32_t capacity;
  xe_view *more;
  if (list->count < (list->more ? list->capacity : XE_VIEWS_HERE)) return true;
  capacity = list->count * 2;
  more = (xe_view *)malloc(capacity * sizeof(*more));
  if (!more) return false;
  memcpy(more, xe_views(list), list->count * sizeof(*more));
  free(list->more);
  list->more = more;
  list->capacity = capacity;
  return true;
}

/* For a key there is none for. False without memory for it. */
static INLINE bool xe_view_add(xe_view_list *list, uint32_t key,
    uint64_t handle) {
  xe_view *view;
  if (!xe_view_reserve(list)) return false;
  view = (list->more ? list->more : list->here) + list->count++;
  view->handle = handle;
  view->key = key;
  view->unused = 0;
  return true;
}

/* After the views were destroyed. */
static INLINE void xe_views_free(xe_view_list *list) {
  free(list->more);
  memset(list, 0, sizeof(*list));
}

#endif
