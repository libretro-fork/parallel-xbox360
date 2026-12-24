/* libretro/core_file_time.h: file times to FATX's 2 seconds, and to 1970. */
#include <stdio.h>

#include "libretro/core_file_time.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

int main(void) {
  const uint64_t epoch = (uint64_t)XE_FILE_TIME_1970;
  uint32_t ns = 1;

  CHECK(xe_file_time_kept(0) == 0);
  CHECK(xe_file_time_kept(1) == 20000000 && xe_file_time_kept(20000000) == 20000000);
  CHECK(xe_file_time_kept(20000001) == 40000000);
  CHECK(xe_file_time_kept(UINT64_MAX) == UINT64_MAX);

  CHECK(xe_file_time_to_unix(epoch, &ns) == 0 && ns == 0);
  CHECK(xe_file_time_to_unix(epoch + 15000001, &ns) == 1 && ns == 500000100);
  /* Before 1970 the seconds are negative and the rest still counts up. */
  CHECK(xe_file_time_to_unix(epoch - 1, &ns) == -1 && ns == 999999900);
  CHECK(xe_file_time_to_unix(0, &ns) == -INT64_C(11644473600) && ns == 0);
  /* 2005-11-22 00:00:00 UTC. */
  CHECK(xe_file_time_to_unix(UINT64_C(127771200000000000), &ns) == INT64_C(1132646400));

  if (failures) return 1;
  printf("PASS: file times\n");
  return 0;
}
