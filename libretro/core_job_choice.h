/* Jobs that are not taken in the order that they came in: of all that wait, a
 * worker takes the one that is missed the most for the work it is. One thread
 * puts them in, any number takes them, without locks. MSVC C89. */
#ifndef XE_CORE_JOB_CHOICE_H
#define XE_CORE_JOB_CHOICE_H
#include <stddef.h>
#include <stdint.h>
#include <retro_atomic.h>
#include <retro_inline.h>

/* How much something is missed, as one word: by 16 each time, less by a quarter
 * with each frame. In the low half, with the low half of its last frame above.
 * One thread adds to it. */
static INLINE uint32_t xe_demand_now(uint32_t demand, uint32_t frame) {
  uint32_t weight = demand & 0xffff;
  uint32_t age = (frame - (demand >> 16)) & 0xffff;
  while (age-- && weight) weight -= (weight + 3) >> 2;
  return weight;
}
static INLINE void xe_demand_add(retro_atomic_int_t *demand, uint32_t frame) {
  uint32_t weight = xe_demand_now(
      (uint32_t)retro_atomic_load_acquire_int(demand), frame) + 16;
  if (weight > 0xffff) weight = 0xffff;
  retro_atomic_store_release_int(demand, (int)((frame << 16) | weight));
}

enum { XE_JOB_SLOT_FREE, XE_JOB_SLOT_READY, XE_JOB_SLOT_TAKEN };
typedef struct xe_job_slot {
  retro_atomic_int_t state;
  retro_atomic_int_t cost;   /* any unit, more than 0 */
  retro_atomic_int_t order;  /* the first of equals goes first */
  retro_atomic_ptr_t demand; /* retro_atomic_int_t, there as long as the slots */
} xe_job_slot;
typedef struct xe_job_choice {
  xe_job_slot *slots;
  size_t count;
  retro_atomic_int_t used;   /* slots that were ever in use */
  retro_atomic_int_t frame;  /* that the demand is as of */
  unsigned next;
} xe_job_choice;

static INLINE void xe_job_choice_init(xe_job_choice *c, xe_job_slot *slots,
    size_t count) {
  size_t i;
  c->slots = slots;
  c->count = count;
  c->next = 0;
  retro_atomic_int_init(&c->used, 0);
  retro_atomic_int_init(&c->frame, 0);
  for (i = 0; i < count; ++i) {
    retro_atomic_int_init(&slots[i].state, XE_JOB_SLOT_FREE);
    retro_atomic_int_init(&slots[i].cost, 1);
    retro_atomic_int_init(&slots[i].order, 0);
    retro_atomic_ptr_init(&slots[i].demand, NULL);
  }
}
/* Where a job can be put, or the count if there is no room. The lowest, so that
 * there is little to look through. */
static INLINE size_t xe_job_choice_room(const xe_job_choice *c) {
  size_t i;
  for (i = 0; i < c->count; ++i)
    if (retro_atomic_load_acquire_int(&c->slots[i].state) == XE_JOB_SLOT_FREE)
      break;
  return i;
}
/* After the job is there, and before a worker is told. */
static INLINE void xe_job_choice_put(xe_job_choice *c, size_t i,
    retro_atomic_int_t *demand, int cost) {
  xe_job_slot *slot = &c->slots[i];
  retro_atomic_store_release_int(&slot->cost, cost > 0 ? cost : 1);
  retro_atomic_store_release_int(&slot->order, (int)c->next++);
  retro_atomic_store_release_ptr(&slot->demand, demand);
  if ((size_t)retro_atomic_load_acquire_int(&c->used) <= i)
    retro_atomic_store_release_int(&c->used, (int)i + 1);
  retro_atomic_store_release_int(&slot->state, XE_JOB_SLOT_READY);
}
/* A worker's: a job that is its own from here on. There has to be one for each
 * that asks, as with a count of them that is taken from before. It can have
 * come to a slot that was looked at already, while another worker took the one
 * that was seen: then it is looked for again. What is read of a slot that
 * another one takes meanwhile only makes for another choice, as a job is taken
 * with its state. */
static INLINE size_t xe_job_choice_take(xe_job_choice *c) {
  for (;;) {
    const uint32_t frame = (uint32_t)retro_atomic_load_acquire_int(&c->frame);
    const size_t used = (size_t)retro_atomic_load_acquire_int(&c->used);
    size_t i, best = c->count;
    uint32_t best_score = 0, best_order = 0;
    for (i = 0; i < used; ++i) {
      const xe_job_slot *slot = &c->slots[i];
      const retro_atomic_int_t *demand;
      uint32_t score, order;
      if (retro_atomic_load_acquire_int(&slot->state) != XE_JOB_SLOT_READY)
        continue;
      demand = (const retro_atomic_int_t *)
          retro_atomic_load_acquire_ptr(&slot->demand);
      score = demand ? xe_demand_now(
          (uint32_t)retro_atomic_load_acquire_int(demand), frame) : 0;
      score = (score << 15) / (uint32_t)retro_atomic_load_acquire_int(&slot->cost);
      order = (uint32_t)retro_atomic_load_acquire_int(&slot->order);
      if (best == c->count || score > best_score ||
          (score == best_score && (int32_t)(order - best_order) < 0)) {
        best = i;
        best_score = score;
        best_order = order;
      }
    }
    if (best != c->count && retro_atomic_cas_int(&c->slots[best].state, XE_JOB_SLOT_READY,
            XE_JOB_SLOT_TAKEN)) return best;
  }
}
/* After the job is gone. */
static INLINE void xe_job_choice_give_back(xe_job_choice *c, size_t i) {
  retro_atomic_store_release_int(&c->slots[i].state, XE_JOB_SLOT_FREE);
}
#endif
