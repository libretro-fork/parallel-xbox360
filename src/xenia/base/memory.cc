/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/memory.h"

#include "xenia/base/logging.h"
#if XE_PLATFORM_WIN32
#include "xenia/base/platform_win.h"
#else
#include <cerrno>
#endif

namespace xe {
namespace memory {

static bool Report(const char* what, void* address, size_t length,
                   PageAccess access) {
#if XE_PLATFORM_WIN32
  const unsigned error = GetLastError();
#else
  const int error = errno;
#endif
  XELOGE("The host does not {} {} bytes at {} for {}: error {}", what, length,
         address, int(access), error);
  return false;
}

bool Commit(void* address, size_t length, PageAccess access) {
  return xe_host_memory_commit(address, length, int(access)) ||
         Report("commit", address, length, access);
}

bool Protect(void* address, size_t length, PageAccess access) {
  return xe_host_memory_protect(address, length, int(access)) ||
         Report("protect", address, length, access);
}

}  // namespace memory
}  // namespace xe
