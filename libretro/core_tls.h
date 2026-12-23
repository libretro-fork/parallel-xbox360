#ifndef XENIA_LIBRETRO_CORE_TLS_H_
#define XENIA_LIBRETRO_CORE_TLS_H_

#include <stdint.h>

#include <retro_inline.h>

/* A thread's local storage is one block: the module's own thread-local
 * data first, as its header sizes it, then the slots the title allocates
 * by index. The header's numbers are the file's, and an index is whatever
 * the title passes. */

/* The slots a thread has when the module says nothing. */
#define XE_TLS_SLOTS_DEFAULT 1024u
/* The indices the kernel hands out: every one of them has a slot, however
 * few the module asks for. */
#define XE_TLS_SLOTS_MIN 256u

struct xe_tls_layout {
  /* The module's data, at the start of the block. */
  uint32_t data_bytes;
  /* How much of it has initial values to copy in. */
  uint32_t copy_bytes;
  /* The slots, after the data. */
  uint32_t slot_bytes;
  uint32_t total_bytes;
};

/* Lays the block out from a module's header, or with @slot_count 0 for a
 * module that has none or asks for no slots, whose data size is then not
 * used. The initial values are cut to the data they are for. Returns 0,
 * with nothing stored, when the sizes do not fit 32 bits. */
static INLINE int xe_tls_layout_make(uint32_t slot_count, uint32_t data_size,
    uint32_t raw_data_size, struct xe_tls_layout *out) {
  uint32_t slots = XE_TLS_SLOTS_DEFAULT, data = 0, copy = 0;
  if (slot_count) {
    slots = slot_count;
    data = data_size;
    copy = raw_data_size < data_size ? raw_data_size : data_size;
  }
  if (slots < XE_TLS_SLOTS_MIN) slots = XE_TLS_SLOTS_MIN;
  if (slots > 0xFFFFFFFFu / 4) return 0;
  if (data > 0xFFFFFFFFu - slots * 4) return 0;
  out->data_bytes = data;
  out->copy_bytes = copy;
  out->slot_bytes = slots * 4;
  out->total_bytes = slots * 4 + data;
  return 1;
}

/* Whether @slot is one of the slots @slot_bytes hold. */
static INLINE int xe_tls_slot_ok(uint32_t slot, uint32_t slot_bytes) {
  return slot < slot_bytes / 4;
}

#endif /* XENIA_LIBRETRO_CORE_TLS_H_ */
