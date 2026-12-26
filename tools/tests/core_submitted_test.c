/* Handles that wait for the GPU: order, growth, and none lost. */
#include "libretro/core_submitted.h"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

int main(void) {
  static xe_submitted_queue queue;
  xe_submitted entry;
  uint64_t put = 0, taken = 0, submission = 1, completed;
  uint32_t seed = 1, round, i, n, capacity = 0, grown = 0;
  CHECK(!xe_submitted_take(&queue, UINT64_MAX, &entry));
  xe_submitted_free(&queue);
  for (round = 0; round < 20000; ++round) {
    seed = seed * 1103515245u + 12345u;
    /* A few on the way as a rule, and many now and then. */
    n = (seed >> 16) % (round % 4000 == 3999 ? 300 : 4);
    for (i = 0; i < n; ++i) {
      CHECK(xe_submitted_put(&queue, submission, put, ~put));
      ++put;
    }
    if (queue.capacity != capacity) { capacity = queue.capacity; ++grown; }
    CHECK(!(capacity & (capacity - 1)) && queue.count <= capacity);
    ++submission;
    completed = submission - (seed >> 24) % 5;
    while (xe_submitted_take(&queue, completed, &entry)) {
      CHECK(entry.handle == taken && entry.extra == ~taken && entry.submission <= completed);
      ++taken;
    }
    CHECK(put - taken == queue.count);
    for (i = 0; i < queue.count; ++i) CHECK(xe_submitted_at(&queue, i)->handle == taken + i);
    CHECK(!queue.count || xe_submitted_at(&queue, 0)->submission > completed);
  }
  CHECK(grown > 1 && grown < 10);
  /* One of an earlier submission after a later one waits with it. */
  while (xe_submitted_take(&queue, UINT64_MAX, &entry)) {}
  CHECK(xe_submitted_put(&queue, 9, 1, 0) && xe_submitted_put(&queue, 5, 2, 0));
  CHECK(!xe_submitted_take(&queue, 8, &entry));
  CHECK(xe_submitted_take(&queue, 9, &entry) && entry.handle == 1);
  CHECK(xe_submitted_take(&queue, 5, &entry) && entry.handle == 2);
  /* Counting past 32 bits. */
  queue.first = 0xFFFFFFFEu;
  for (i = 0; i < 5; ++i) CHECK(xe_submitted_put(&queue, i, i, 0));
  CHECK(xe_submitted_reserve(&queue, capacity) && queue.capacity > capacity);
  for (i = 0; i < 5; ++i) CHECK(xe_submitted_take(&queue, i, &entry) && entry.handle == i);
  CHECK(!xe_submitted_reserve(&queue, 0xFFFFFFFFu));
  xe_submitted_free(&queue);
  CHECK(!queue.capacity && xe_submitted_put(&queue, 1, 1, 1));
  xe_submitted_free(&queue);
  puts("submitted handles: PASS");
  return 0;
}
