/* libretro/core_tls.h: a thread's local storage laid out from a module
 * header's numbers, and which indices are slots of it. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_tls.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

int main(void) {
  struct xe_tls_layout l;

  /* No header, or one that asks for no slots: the default, and no data
   * whatever size the header gives for it. */
  CHECK(xe_tls_layout_make(0, 0, 0, &l));
  CHECK(l.slot_bytes == 4096 && l.data_bytes == 0 && l.copy_bytes == 0 &&
        l.total_bytes == 4096);
  CHECK(xe_tls_layout_make(0, 0x1000, 0x800, &l));
  CHECK(l.slot_bytes == 4096 && l.data_bytes == 0 && l.copy_bytes == 0 &&
        l.total_bytes == 4096);

  /* A usual header: 64 slots asked for, 256 given, since the kernel hands
   * out indices up to 255. */
  CHECK(xe_tls_layout_make(64, 0x120, 0x40, &l));
  CHECK(l.slot_bytes == 1024 && l.data_bytes == 0x120 &&
        l.copy_bytes == 0x40 && l.total_bytes == 1024 + 0x120);
  CHECK(xe_tls_layout_make(1, 0, 0, &l) && l.slot_bytes == 1024);
  CHECK(xe_tls_layout_make(255, 0, 0, &l) && l.slot_bytes == 1024);
  CHECK(xe_tls_layout_make(256, 0, 0, &l) && l.slot_bytes == 1024);
  CHECK(xe_tls_layout_make(257, 0, 0, &l) && l.slot_bytes == 1028);
  CHECK(xe_tls_layout_make(2000, 16, 16, &l) && l.slot_bytes == 8000 &&
        l.total_bytes == 8016 && l.copy_bytes == 16);

  /* Initial values for more than the data there is: cut to the data. */
  CHECK(xe_tls_layout_make(64, 0x100, 0x101, &l) && l.copy_bytes == 0x100);
  CHECK(xe_tls_layout_make(64, 0x100, 0xFFFFFFFFu, &l) &&
        l.copy_bytes == 0x100);
  CHECK(xe_tls_layout_make(64, 0, 0x1000, &l) && l.copy_bytes == 0 &&
        l.data_bytes == 0);

  /* Sizes that do not fit: so many slots that four bytes each wrap, and
   * data that wraps the sum. */
  memset(&l, 0x5A, sizeof(l));
  CHECK(!xe_tls_layout_make(0x40000000u, 0, 0, &l));
  CHECK(!xe_tls_layout_make(0x40000001u, 0, 0, &l));
  CHECK(!xe_tls_layout_make(0xFFFFFFFFu, 0, 0, &l));
  CHECK(!xe_tls_layout_make(64, 0xFFFFFC00u, 0, &l));
  CHECK(!xe_tls_layout_make(64, 0xFFFFFFFFu, 0, &l));
  CHECK(!xe_tls_layout_make(0x3FFFFFFFu, 4, 0, &l));
  CHECK(l.slot_bytes == 0x5A5A5A5Au && l.total_bytes == 0x5A5A5A5Au);
  /* The largest that do. */
  CHECK(xe_tls_layout_make(0x3FFFFFFFu, 3, 3, &l));
  CHECK(l.slot_bytes == 0xFFFFFFFCu && l.total_bytes == 0xFFFFFFFFu);
  CHECK(xe_tls_layout_make(64, 0xFFFFFBFFu, 0, &l));
  CHECK(l.total_bytes == 0xFFFFFFFFu);

  /* Slots of a block with 256: the last, one past it, and indices whose
   * four-byte offset wraps back inside. */
  CHECK(xe_tls_slot_ok(0, 1024));
  CHECK(xe_tls_slot_ok(255, 1024));
  CHECK(!xe_tls_slot_ok(256, 1024));
  CHECK(!xe_tls_slot_ok(257, 1024));
  CHECK(!xe_tls_slot_ok(0x40000000u, 1024));
  CHECK(!xe_tls_slot_ok(0x40000001u, 1024));
  CHECK(!xe_tls_slot_ok(0xFFFFFFFFu, 1024));
  CHECK(!xe_tls_slot_ok(0, 0));
  CHECK(!xe_tls_slot_ok(0, 3));
  CHECK(xe_tls_slot_ok(0, 4) && !xe_tls_slot_ok(1, 4));
  CHECK(xe_tls_slot_ok(0x3FFFFFFEu, 0xFFFFFFFCu));
  CHECK(!xe_tls_slot_ok(0x3FFFFFFFu, 0xFFFFFFFCu));

  CHECK(XE_TLS_SLOTS_DEFAULT == 1024 && XE_TLS_SLOTS_MIN == 256);

  if (failures) {
    printf("core_tls_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_tls_test: ok\n");
  return 0;
}
