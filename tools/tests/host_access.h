/* What the host lets a program do with an address, for tests: XE_HOST_PAGE_NONE,
 * READ or WRITE. MSVC C89. */
#ifndef HOST_ACCESS_H
#define HOST_ACCESS_H
#include "libretro/core_host_memory.h"
#ifndef _WIN32
#include <unistd.h>
#endif

static int host_access(const void *at) {
#ifdef _WIN32
  return xe_host_memory_allows(at, 1) ? XE_HOST_PAGE_WRITE :
      xe_host_memory_allows(at, 0) ? XE_HOST_PAGE_READ : XE_HOST_PAGE_NONE;
#else
  /* The system itself reads the byte there, and writes it back, without a
   * signal if it may not. */
  int ends[2], access = XE_HOST_PAGE_NONE;
  if (pipe(ends)) return -1;
  if (write(ends[1], at, 1) == 1) {
    access = XE_HOST_PAGE_READ;
    if (read(ends[0], (void *)at, 1) == 1) access = XE_HOST_PAGE_WRITE;
  }
  close(ends[0]);
  close(ends[1]);
  return access;
#endif
}
#endif
