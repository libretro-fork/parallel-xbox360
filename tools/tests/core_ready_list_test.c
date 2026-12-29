/* core_ready_list.h against plain arrays of the same things. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libretro/core_ready_list.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define ITEMS 40

typedef struct thread {
  int number, level; /* -1 while it is in none, 32 in the other list */
  xe_ready_link link;
} thread;

static thread threads[ITEMS];
static thread *plain[33][ITEMS];
static int counts[33];
static xe_ready_queue queue;
static xe_ready_list other;
static uint32_t state = 1;

static uint32_t next(uint32_t limit) {
  state = state * 1664525u + 1013904223u;
  return (state >> 8) % limit;
}

static void plain_insert(thread *t, int level, int at) {
  memmove(&plain[level][at + 1], &plain[level][at],
      (size_t)(counts[level] - at) * sizeof(plain[0][0]));
  plain[level][at] = t;
  ++counts[level];
  t->level = level;
}

static void plain_remove(thread *t) {
  thread **list = plain[t->level];
  int at = 0;
  while (list[at] != t) ++at;
  --counts[t->level];
  memmove(&list[at], &list[at + 1],
      (size_t)(counts[t->level] - at) * sizeof(list[0]));
  t->level = -1;
}

static void check_list(const xe_ready_list *list, int level) {
  const xe_ready_link *link = list->first, *previous = NULL;
  int i;
  for (i = 0; i < counts[level]; ++i) {
    CHECK(link && link->item == plain[level][i]);
    CHECK(link->previous == previous);
    previous = link;
    link = link->next;
  }
  CHECK(!link && list->last == previous);
}

static void check(void) {
  uint32_t summary = 0;
  int level, highest = -1;
  for (level = 0; level < XE_READY_LEVELS; ++level) {
    check_list(&queue.levels[level], level);
    if (counts[level]) {
      summary |= (uint32_t)1 << level;
      highest = level;
    }
  }
  check_list(&other, 32);
  CHECK(xe_ready_queue_summary(&queue) == summary);
  CHECK(xe_ready_highest(summary) == highest);
  /* What goes instead of the first of a level, which need not be the
   * highest. */
  level = (int)next(32);
  if (counts[level]) {
    thread *expected = NULL;
    int at;
    for (at = 31; at >= 0 && !expected; --at) {
      if (at != level && counts[at]) expected = plain[at][0];
      else if (at == level && counts[at] > 1) expected = plain[at][1];
    }
    {
      const xe_ready_link *link =
          xe_ready_queue_after(&queue, &plain[level][0]->link, level);
      CHECK(expected ? link && link->item == expected : !link);
    }
  }
}

int main(void) {
  int i, round;
  for (i = 0; i < 32; ++i) {
    CHECK(xe_ready_highest((uint32_t)1 << i) == i);
    CHECK(xe_ready_highest(0xFFFFFFFFu >> (31 - i)) == i);
  }
  CHECK(xe_ready_highest(0) == -1);
  for (i = 0; i < ITEMS; ++i) {
    threads[i].number = i;
    threads[i].level = -1;
    threads[i].link.item = &threads[i];
  }
  for (round = 0; round < 100000; ++round) {
    thread *t = &threads[next(ITEMS)];
    if (t->level == 32) {
      xe_ready_list_remove(&other, &t->link);
      plain_remove(t);
    } else if (t->level >= 0) {
      const int level = t->level;
      xe_ready_queue_remove(&queue, &t->link, level);
      plain_remove(t);
      CHECK(!t->link.next && !t->link.previous);
    } else if (!next(3)) {
      const int first = (int)next(2);
      if (first) xe_ready_list_prepend(&other, &t->link);
      else xe_ready_list_append(&other, &t->link);
      plain_insert(t, 32, first ? 0 : counts[32]);
    } else {
      /* Few levels at times, for some with many. */
      const int level = (int)next((round / 1000) % 2 ? 32 : 3);
      const int first = (int)next(2);
      xe_ready_queue_add(&queue, &t->link, level, first);
      plain_insert(t, level, first ? 0 : counts[level]);
    }
    check();
    if (!next(5000)) {
      /* All of a level goes to the end of the list, as at the end. */
      const int level = (int)next(32);
      xe_ready_list_take(&other, &queue.levels[level]);
      while (counts[level]) {
        t = plain[level][0];
        plain_remove(t);
        plain_insert(t, 32, counts[32]);
      }
      retro_atomic_store_relaxed_int(&queue.summary,
          (int)(xe_ready_queue_summary(&queue) & ~((uint32_t)1 << level)));
      check();
    }
  }
  puts("PASS: 100000 changes of ready, blocked and suspended lists");
  return 0;
}
