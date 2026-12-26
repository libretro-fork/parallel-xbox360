/* A title's critical section as generated code takes and gives it back when
 * nobody else wants it, without the way into the kernel. Everything else is
 * the exports': one that is contended, spun on, entered again by its owner,
 * left by another thread or no address at all. MSVC C89. */
#ifndef XE_CORE_GUEST_LOCK_H
#define XE_CORE_GUEST_LOCK_H
#include <stdint.h>

#include <boolean.h>
#include <retro_inline.h>

/* Where things are, from the section's address in r3... */
#define XE_GUEST_LOCK_COUNT     0x10 /* host order: -1 free, 0 taken, more: waiters */
#define XE_GUEST_LOCK_RECURSION 0x14 /* big-endian from here */
#define XE_GUEST_LOCK_OWNER     0x18 /* the owner's KTHREAD */
/* ...and the running thread's KTHREAD from its PCR in r13. */
#define XE_GUEST_PCR_THREAD     0x100
/* A recursion count of 1 as it is in memory. */
#define XE_GUEST_LOCK_ONCE      0x01000000u
/* The last address the host has where the title has it: from 0xE0000000 on
 * it can be a page further. */
#define XE_GUEST_LOCK_ADDRESS_MAX 0xDFFFFFFFu

/* Whether nobody has initialised it yet, in memory that was cleared: its count
 * would be that of one that is taken, but nobody has it to give it back. A
 * thread is to wait until it is initialised, and must not count itself in
 * before. @words are its seven, the first of which is written last. */
static INLINE bool xe_guest_lock_is_blank(const uint32_t *words) {
  return !(words[0] | words[1] | words[2] | words[3] | words[4] | words[5] |
      words[6]);
}

#endif
