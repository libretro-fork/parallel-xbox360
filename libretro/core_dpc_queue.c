#include "core_dpc_queue.h"

#include <stdlib.h>

typedef struct call {
  uint32_t arg1, arg2;
} call;

typedef struct xe_dpc_entry {
  mpsc_stack_node_t node; /* first */
  struct xe_dpc_entry *in_bucket; /* unchanged once it is in one */
  struct xe_dpc_entry *next;
  uint32_t dpc;
  /* The arguments while it waits. Whoever takes them out of here has it: the
   * runner, or one that takes it back. */
  retro_atomic_ptr_t call;
  /* It is on its way to the runner, waiting or not. */
  retro_atomic_int_t linked;
} xe_dpc_entry;

void xe_dpc_queue_init(xe_dpc_queue *queue) {
  unsigned i;
  for (i = 0; i < XE_DPC_BUCKETS; ++i)
    retro_atomic_ptr_init(&queue->buckets[i], NULL);
  mpsc_stack_init(&queue->queued);
  xe_pointer_pool_init(&queue->spare);
  queue->ready = NULL;
}

void xe_dpc_queue_free(xe_dpc_queue *queue) {
  unsigned i;
  void *record;
  for (i = 0; i < XE_DPC_BUCKETS; ++i) {
    xe_dpc_entry *entry = (xe_dpc_entry *)
        retro_atomic_exchange_ptr(&queue->buckets[i], NULL);
    while (entry) {
      xe_dpc_entry *next = entry->in_bucket;
      free(retro_atomic_load_acquire_ptr(&entry->call));
      free(entry);
      entry = next;
    }
  }
  while ((record = xe_pointer_pool_take(&queue->spare)) != NULL) free(record);
  xe_dpc_queue_init(queue);
}

static retro_atomic_ptr_t *bucket_of(xe_dpc_queue *queue, uint32_t dpc) {
  uint32_t key = dpc >> 2;
  return &queue->buckets[(key ^ (key >> 6) ^ (key >> 13)) % XE_DPC_BUCKETS];
}

static xe_dpc_entry *find_from(xe_dpc_entry *entry, uint32_t dpc) {
  while (entry && entry->dpc != dpc) entry = entry->in_bucket;
  return entry;
}

static xe_dpc_entry *find(xe_dpc_queue *queue, uint32_t dpc) {
  return find_from((xe_dpc_entry *)
      retro_atomic_load_acquire_ptr(bucket_of(queue, dpc)), dpc);
}

static xe_dpc_entry *find_or_add(xe_dpc_queue *queue, uint32_t dpc) {
  retro_atomic_ptr_t *bucket = bucket_of(queue, dpc);
  xe_dpc_entry *made = NULL;
  for (;;) {
    xe_dpc_entry *first = (xe_dpc_entry *)
        retro_atomic_load_acquire_ptr(bucket);
    xe_dpc_entry *found = find_from(first, dpc);
    if (found) {
      free(made);
      return found;
    }
    if (!made) {
      made = (xe_dpc_entry *)calloc(1, sizeof(*made));
      if (!made) return NULL;
      made->dpc = dpc;
      retro_atomic_ptr_init(&made->call, NULL);
      retro_atomic_int_init(&made->linked, 0);
    }
    made->in_bucket = first;
    if (retro_atomic_cas_ptr(bucket, first, made)) return made;
  }
}

static void give_back(xe_dpc_queue *queue, call *record) {
  if (!xe_pointer_pool_put(&queue->spare, record)) free(record);
}

int xe_dpc_queue_push(xe_dpc_queue *queue, uint32_t dpc, uint32_t arg1,
    uint32_t arg2) {
  xe_dpc_entry *entry = find_or_add(queue, dpc);
  call *record;
  if (!entry || retro_atomic_load_acquire_ptr(&entry->call)) return 0;
  record = (call *)xe_pointer_pool_take(&queue->spare);
  if (!record) record = (call *)malloc(sizeof(*record));
  if (!record) return 0;
  record->arg1 = arg1;
  record->arg2 = arg2;
  if (!retro_atomic_cas_ptr(&entry->call, NULL, record)) {
    give_back(queue, record);
    return 0;
  }
  /* The runner unlinks it before it looks for arguments, so one that is
   * linked still will be found to have these. */
  if (!retro_atomic_fetch_or_int(&entry->linked, 1))
    mpsc_stack_push(&queue->queued, &entry->node);
  return 1;
}

int xe_dpc_queue_remove(xe_dpc_queue *queue, uint32_t dpc) {
  xe_dpc_entry *entry = find(queue, dpc);
  call *record = entry
      ? (call *)retro_atomic_exchange_ptr(&entry->call, NULL) : NULL;
  if (!record) return 0;
  give_back(queue, record);
  return 1;
}

int xe_dpc_queue_has(xe_dpc_queue *queue, uint32_t dpc) {
  xe_dpc_entry *entry = find(queue, dpc);
  return entry && retro_atomic_load_acquire_ptr(&entry->call);
}

int xe_dpc_queue_pop(xe_dpc_queue *queue, uint32_t *dpc, uint32_t *arg1,
    uint32_t *arg2) {
  for (;;) {
    xe_dpc_entry *entry = queue->ready;
    call *record;
    if (!entry) {
      /* The last in comes first: turned round. */
      mpsc_stack_node_t *node = mpsc_stack_drain(&queue->queued);
      if (!node) return 0;
      while (node) {
        entry = (xe_dpc_entry *)node;
        node = node->next;
        entry->next = queue->ready;
        queue->ready = entry;
      }
      continue;
    }
    queue->ready = entry->next;
    retro_atomic_fetch_and_int(&entry->linked, 0);
    record = (call *)retro_atomic_exchange_ptr(&entry->call, NULL);
    if (!record) continue; /* taken back */
    *dpc = entry->dpc;
    *arg1 = record->arg1;
    *arg2 = record->arg2;
    give_back(queue, record);
    return 1;
  }
}

void xe_later_queue_init(xe_later_queue *queue) {
  mpsc_stack_init(&queue->queued);
  queue->first = queue->last = NULL;
}

void xe_later_queue_push(xe_later_queue *queue, xe_later *item,
    int64_t due_us) {
  item->due_us = due_us;
  item->next = NULL;
  mpsc_stack_push(&queue->queued, &item->node);
}

xe_later *xe_later_queue_pop(xe_later_queue *queue, int64_t now_us,
    int64_t *wait_us) {
  mpsc_stack_node_t *node = mpsc_stack_drain(&queue->queued);
  xe_later *item, *first = NULL, *last = (xe_later *)node;
  while (node) {
    item = (xe_later *)node;
    node = node->next;
    item->next = first;
    first = item;
  }
  if (first) {
    if (queue->last) queue->last->next = first;
    else queue->first = first;
    queue->last = last;
  }
  item = queue->first;
  if (!item) {
    *wait_us = -1;
    return NULL;
  }
  if (item->due_us > now_us) {
    *wait_us = item->due_us - now_us;
    return NULL;
  }
  *wait_us = 0;
  queue->first = item->next;
  if (!queue->first) queue->last = NULL;
  item->next = NULL;
  return item;
}
