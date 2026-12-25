/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2014 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/debugging.h"

#include "xenia/base/platform_win.h"

namespace xe {
namespace debugging {

bool IsDebuggerAttached() { return ::IsDebuggerPresent() != 0; }

void Break() {
  // With no debugger to take it, the exception would end the process.
  if (IsDebuggerAttached()) {
    __debugbreak();
  }
}

namespace internal {
void DebugPrint(const char* s) { OutputDebugStringA(s); }
}  // namespace internal

}  // namespace debugging
}  // namespace xe
