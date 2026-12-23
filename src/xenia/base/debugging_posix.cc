/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2017 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <fcntl.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

#include "xenia/base/debugging.h"

#include <csignal>
#include <cstdarg>

#include "xenia/base/string_buffer.h"

namespace xe {
namespace debugging {

bool IsDebuggerAttached() {
  // The tracer's process id is a line of /proc/self/status, well inside its
  // first few kilobytes. Read into this frame: nothing is allocated.
  char status[4096];
  const int fd = open("/proc/self/status", O_RDONLY);
  if (fd < 0) {
    return false;
  }
  size_t size = 0;
  for (;;) {
    const ssize_t got = read(fd, status + size, sizeof(status) - 1 - size);
    if (got <= 0) {
      break;
    }
    size += size_t(got);
    if (size == sizeof(status) - 1) {
      break;
    }
  }
  close(fd);
  status[size] = 0;
  const char* line = std::strstr(status, "TracerPid:");
  return line && std::strtoul(line + 10, nullptr, 10) != 0;
}

void Break() {
  if (!IsDebuggerAttached()) {
    return;
  }
#if defined(__clang__)
  __builtin_debugtrap();
#else
  std::raise(SIGTRAP);
#endif
}

namespace internal {
// There is no debugger channel to print to here, and the core writes nothing
// to the process's own output: every caller logs the same text.
void DebugPrint(const char* s) { (void)s; }
}  // namespace internal

}  // namespace debugging
}  // namespace xe
