/* Resolve output, watches and guest RAM as a model. One thread resolves pages
 * that overlap and submits, others read and write them, as they do after a
 * fault, and give memory away. Each page has a number that goes up with each
 * resolve: what is read is never older than what the GPU was through with, and
 * no copy lands over what was written since. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#define give_way() SwitchToThread()
#else
#include <sched.h>
#define give_way() sched_yield()
#endif

#include <rthreads/rthreads.h>

#include "libretro/core_resolve_provide.h"

#define CHECK(x)                                           \
  do {                                                     \
    if (!(x)) {                                            \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      exit(1);                                             \
    }                                                      \
  } while (0)

#define PAGES 96
#define STEPS 12000
#define WRITTEN 0x40000000

static xe_resolve_readback pages;
static xe_resolve_owners owners;
static xe_resolve_rearm rearm;
static xe_page_claims claims;
static retro_atomic_64_t submitted;
/* The GPU's memory and the guest's, by page. */
static retro_atomic_int_t device[PAGES], guest[PAGES];
/* What a read that begins now has at least, and whether it faults. */
static retro_atomic_int_t promised[PAGES];
/* The last one that was resolved, which the GPU may not have yet. */
static retro_atomic_int_t resolved[PAGES];
static int armed[PAGES]; /* under the kernel's lock, as the real ones */
static slock_t *kernel;
static retro_atomic_int_t stop, copies, refused;
static int slot_used[XE_CLAIM_SLOTS];
static int fails;
static retro_atomic_int_t asked;

static uint64_t submitted_through(void *context) {
  const uint64_t through = (uint64_t)retro_atomic_load_acquire_64(&submitted);
  (void)context;
  /* Much can happen until this is looked at. */
  if (retro_atomic_fetch_add_int(&asked, 1) % 3 == 0) give_way();
  return through;
}

static int copy(void *context, uint64_t key, uint64_t submission,
    const xe_resolve_copy_plan *ranges, uint32_t slot) {
  xe_resolve_copy_cursor cursor = xe_resolve_cursor_make(ranges);
  xe_memexport_run run;
  (void)context;
  (void)key;
  CHECK(submission <= submitted_through(NULL));
  CHECK(!slot_used[slot]);
  slot_used[slot] = 1;
  /* It fails now and then, as it does when a device is lost. */
  if (retro_atomic_fetch_add_int(&copies, 1) % 50 == 49 && fails) {
    retro_atomic_fetch_add_int(&refused, 1);
    slot_used[slot] = 0;
    return 0;
  }
  while (xe_resolve_next(&cursor, &run)) {
    uint32_t page;
    for (page = run.base / 4096; page < (run.base + run.size) / 4096; ++page) {
      const int value = retro_atomic_load_acquire_int(&device[page]);
      if (page % 5 == 0) give_way();
      retro_atomic_store_release_int(&guest[page], value);
    }
  }
  slot_used[slot] = 0;
  return 1;
}

static xe_resolve_provider provider;

static uint32_t random_of(uint32_t *seed) {
  *seed ^= *seed << 13;
  *seed ^= *seed >> 17;
  *seed ^= *seed << 5;
  return *seed;
}

/* As the fault handler: once without the lock, for what takes long, and then
 * with it until the page is free to go. */
static void access_page(uint32_t page, int write) {
  int faults;
  slock_lock(kernel);
  faults = armed[page];
  slock_unlock(kernel);
  if (!faults) return;
  xe_resolve_note_read(&provider, page * 4096, 4096);
  xe_resolve_provide(&provider, page * 4096, 4096, write);
  slock_lock(kernel);
  if (armed[page]) {
    xe_resolve_provide(&provider, page * 4096, 4096, write);
    armed[page] = 0;
  }
  slock_unlock(kernel);
}

static void reader(void *data) {
  uint32_t seed = (uint32_t)((char *)data - (char *)guest) * 7919 + 5;
  while (!retro_atomic_load_acquire_int(&stop)) {
    const uint32_t page = random_of(&seed) % (PAGES / 2);
    const int least = retro_atomic_load_acquire_int(&promised[page]);
    const int failed = retro_atomic_load_acquire_int(&refused);
    int value;
    access_page(page, 0);
    value = retro_atomic_load_acquire_int(&guest[page]);
    /* Older only if it was resolved again, which the GPU is not through with,
     * or if it could not be copied, which is then due with the next one. */
    if (value < least && retro_atomic_load_acquire_int(&resolved[page]) == least)
      CHECK(fails && (failed || retro_atomic_load_acquire_int(&refused)));
  }
}

/* The upper half is for writes: each page is of one writer. */
static void writer(void *data) {
  const uint32_t mine = (uint32_t)((char *)data - (char *)guest);
  uint32_t seed = mine * 104729 + 11;
  while (!retro_atomic_load_acquire_int(&stop)) {
    const uint32_t page =
        PAGES / 2 + random_of(&seed) % (PAGES / 4) * 2 + mine % 2;
    /* What the title can know that the GPU was through with. */
    const int newest = retro_atomic_load_acquire_int(&promised[page]);
    const int given = random_of(&seed) % 16 == 0;
    int i;
    if (given) {
      /* Its watch stays, as it can be that of a resolve since. */
      xe_resolve_discard(&provider, page * 4096, 4096);
    } else {
      access_page(page, 1);
    }
    retro_atomic_store_release_int(&guest[page], WRITTEN | newest);
    for (i = 0; i < 20; ++i) {
      const int value = retro_atomic_load_acquire_int(&guest[page]);
      if (i % 4 == 0) give_way();
      /* Only what was resolved since may take its place, and what could not
       * be copied then. */
      CHECK((value & WRITTEN) || value > newest || fails);
    }
  }
}

static void gpu(void) {
  int number[PAGES], wanted[PAGES];
  uint64_t submission = 1;
  uint32_t seed = 12345, step, i;
  memset(number, 0, sizeof(number));
  memset(wanted, 0, sizeof(wanted));
  for (step = 0; step < STEPS; ++step) {
    xe_memexport_cursor cursor;
    xe_memexport_run run;
    const uint32_t count = 1 + random_of(&seed) % 3;
    for (i = 0; i < count; ++i) {
      /* Few places, so that one is often resolved again. */
      const uint32_t half = random_of(&seed) % 2 * (PAGES / 2);
      const uint32_t first = half + random_of(&seed) % 6 * 7;
      const uint32_t size = 1 + random_of(&seed) % 2 * 11;
      uint32_t page;
      CHECK(first + size <= half + PAGES / 2);
      for (page = first; page < first + size; ++page) {
        wanted[page] = ++number[page];
        retro_atomic_store_release_int(&resolved[page], wanted[page]);
      }
      CHECK(xe_resolve_record(&provider, first * 4096, size * 4096, submission,
          step, 1) >= 0);
      slock_lock(kernel);
      for (page = first; page < first + size; ++page) armed[page] = 1;
      slock_unlock(kernel);
    }
    if (random_of(&seed) % 4 == 0) give_way();
    /* The GPU does what it was given before anyone hears that it has it. */
    for (i = 0; i < PAGES; ++i)
      retro_atomic_store_release_int(&device[i], wanted[i]);
    retro_atomic_store_release_64(&submitted, (int64_t)submission);
    retro_atomic_thread_fence_seq_cst();
    if (xe_resolve_rearm_begin(&rearm, &cursor)) {
      slock_lock(kernel);
      while (xe_memexport_next(&cursor, &run))
        for (i = run.base / 4096; i < (run.base + run.size) / 4096; ++i)
          armed[i] = 1;
      slock_unlock(kernel);
      xe_resolve_rearm_finish(&rearm);
    }
    for (i = 0; i < PAGES; ++i)
      retro_atomic_store_release_int(&promised[i], wanted[i]);
    ++submission;
  }
}

static void test_claims(void) {
  uint32_t a, b;
  CHECK(xe_page_claims_mask(0, 0, 31) == UINT32_MAX);
  CHECK(xe_page_claims_mask(0, 3, 3) == 8 && xe_page_claims_mask(1, 30, 33) == 3);
  xe_page_claims_take(&claims, 30, 70);
  CHECK(retro_atomic_load_acquire_int(&claims.words[1]) == -1);
  xe_page_claims_take(&claims, 71, 95); /* next to it is not in it */
  xe_page_claims_wait(&claims, 0, 29);
  xe_page_claims_release(&claims, 30, 70);
  xe_page_claims_wait(&claims, 30, 70);
  CHECK(retro_atomic_load_acquire_int(&claims.words[2]) ==
      (int)xe_page_claims_mask(2, 71, 95));
  xe_page_claims_release(&claims, 71, 95);
  xe_page_claims_take(&claims, 0, XE_CLAIM_PAGES - 1);
  xe_page_claims_release(&claims, 0, XE_CLAIM_PAGES - 1);
  a = xe_page_claims_take_slot(&claims);
  b = xe_page_claims_take_slot(&claims);
  CHECK(a != b && a < XE_CLAIM_SLOTS && b < XE_CLAIM_SLOTS);
  xe_page_claims_release_slot(&claims, a);
  CHECK(xe_page_claims_take_slot(&claims) == a);
  xe_page_claims_release_slot(&claims, a);
  xe_page_claims_release_slot(&claims, b);
}

/* What happens one after the other. */
static void test_rules(void) {
  xe_memexport_cursor cursor;
  xe_memexport_run run;
  xe_resolve_owner_state *row;
  /* Pages 2 to 4, with a part of the first and of the last. */
  const uint32_t address = 2 * 4096 + 512, length = 2 * 4096;
  CHECK(xe_resolve_record(&provider, address, length, 9, 0, 1) == 0);
  CHECK((row = xe_resolve_owners_find(&owners, xe_resolve_key(address, length))) != NULL);
  /* Not submitted: a write goes ahead, and only the first page is clipped. */
  xe_resolve_provide(&provider, 2 * 4096, 4096, 1);
  CHECK(xe_resolve_state_load(row) ==
      xe_resolve_state_make(9, XE_RESOLVE_COPYABLE | XE_RESOLVE_CLIP_FIRST));
  CHECK(!retro_atomic_load_acquire_int(&copies));
  CHECK(xe_resolve_rearm_begin(&rearm, &cursor));
  CHECK(xe_memexport_next(&cursor, &run) && run.base == 2 * 4096 &&
      run.size == 3 * 4096 && !xe_memexport_next(&cursor, &run));
  xe_resolve_rearm_finish(&rearm);
  /* A read is noted, and copies once. */
  retro_atomic_store_release_64(&submitted, 9);
  xe_resolve_note_read(&provider, 3 * 4096, 1);
  xe_resolve_provide(&provider, 3 * 4096, 1, 0);
  xe_resolve_provide(&provider, 4 * 4096, 1, 0);
  CHECK(retro_atomic_load_acquire_int(&copies) == 1);
  CHECK(!xe_resolve_rearm_begin(&rearm, &cursor));
  CHECK(xe_resolve_record(&provider, address, length, 10, 0, 1) == 1);
  CHECK(xe_resolve_record(&provider, address, length, 10, 0, 0) == 0);
  /* One that cannot be copied is not, and nothing that was given away. */
  retro_atomic_store_release_64(&submitted, 10);
  xe_resolve_provide(&provider, address, length, 0);
  CHECK(xe_resolve_record(&provider, address, length, 10, 0, 1) == 0);
  xe_resolve_discard(&provider, address, length);
  xe_resolve_provide(&provider, address, length, 0);
  CHECK(retro_atomic_load_acquire_int(&copies) == 1);
}

static void read_first(void *data) {
  (void)data;
  xe_resolve_provide(&provider, 8 * 4096, 4096, 0);
}

/* Resolved again between a look at its state and one at its pages: a page that
 * was given away before is not taken for one of the earlier resolve. */
static void test_again(void) {
  int round;
  for (round = 1; round <= 50; ++round) {
    uint32_t slots[XE_CLAIM_SLOTS], i;
    sthread_t *thread;
    CHECK(xe_resolve_record(&provider, 8 * 4096, 2 * 4096, round * 2 - 1, 0, 1)
        >= 0);
    retro_atomic_store_release_64(&submitted, round * 2 - 1);
    retro_atomic_store_release_int(&device[9], round);
    xe_resolve_discard(&provider, 9 * 4096, 4096);
    retro_atomic_store_release_int(&guest[9], WRITTEN);
    for (i = 0; i < XE_CLAIM_SLOTS; ++i)
      slots[i] = xe_page_claims_take_slot(&claims);
    CHECK((thread = sthread_create(read_first, NULL)) != NULL);
    while (!retro_atomic_load_acquire_int(&claims.words[0])) give_way();
    for (i = 0; i < 100; ++i) give_way();
    CHECK(xe_resolve_record(&provider, 8 * 4096, 2 * 4096, round * 2, 0, 1)
        >= 0);
    for (i = 0; i < XE_CLAIM_SLOTS; ++i)
      xe_page_claims_release_slot(&claims, slots[i]);
    sthread_join(thread);
    CHECK(retro_atomic_load_acquire_int(&guest[9]) == WRITTEN);
  }
}

static void start(void) {
  xe_resolve_owners_reset(&owners);
  xe_resolve_rearm_reset(&rearm);
  retro_atomic_64_init(&submitted, 0);
  retro_atomic_int_init(&copies, 0);
}

/* With and without copies that fail. */
static void run(int failing) {
  sthread_t *threads[4];
  int i;
  xe_resolve_owner_set(&pages, 0, XE_MEMEXPORT_BUFFER_SIZE, 0);
  memset((void *)guest, 0, sizeof(guest));
  for (i = 0; i < PAGES; ++i) {
    retro_atomic_int_init(&device[i], 0);
    retro_atomic_int_init(&promised[i], 0);
    retro_atomic_int_init(&resolved[i], 0);
    armed[i] = 0;
  }
  retro_atomic_int_init(&stop, 0);
  retro_atomic_int_init(&refused, 0);
  fails = failing;
  start();
  threads[0] = sthread_create(reader, (char *)guest + 1);
  threads[1] = sthread_create(reader, (char *)guest + 2);
  threads[2] = sthread_create(writer, (char *)guest + 3);
  threads[3] = sthread_create(writer, (char *)guest + 4);
  for (i = 0; i < 4; ++i) CHECK(threads[i]);
  gpu();
  /* Each copy that failed is due with what comes next, which came. */
  retro_atomic_store_release_int(&stop, 1);
  for (i = 0; i < 4; ++i) sthread_join(threads[i]);
  for (i = 0; i < (int)(XE_CLAIM_PAGES / 32); ++i)
    CHECK(!retro_atomic_load_acquire_int(&claims.words[i]));
  CHECK(!retro_atomic_load_acquire_int(&claims.slots));
  CHECK(retro_atomic_load_acquire_int(&copies) > 1000);
  printf("PASS resolve output for readers and writers: %d copies, %d that failed\n",
      retro_atomic_load_acquire_int(&copies),
      retro_atomic_load_acquire_int(&refused));
}

int main(void) {
  CHECK(xe_page_claims_init(&claims));
  CHECK(xe_resolve_readback_init_slots(&pages, 0, XE_CLAIM_SLOTS));
  CHECK((kernel = slock_new()) != NULL);
  provider.pages = &pages;
  provider.owners = &owners;
  provider.rearm = &rearm;
  provider.claims = &claims;
  provider.submitted = submitted_through;
  provider.copy = copy;
  start();
  test_claims();
  test_rules();
  start();
  test_again();
  run(0);
  run(1);
  xe_resolve_readback_destroy(&pages);
  xe_page_claims_free(&claims);
  slock_free(kernel);
  return 0;
}
