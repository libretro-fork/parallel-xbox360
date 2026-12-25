/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/thread_object.h"

#if defined(__MINGW32__)

#include <windows.h>

namespace xe {

static thread_local ThreadObjectNode* nodes = nullptr;

void RegisterThreadObject(ThreadObjectNode* node) {
  node->next = nodes;
  nodes = node;
}

static void NTAPI ThreadObjectCallback(PVOID, DWORD reason, PVOID ending) {
  // |ending| is set when the whole process ends, which frees everything.
  if (reason != DLL_THREAD_DETACH && (reason != DLL_PROCESS_DETACH || ending)) {
    return;
  }
  while (ThreadObjectNode* node = nodes) {
    nodes = node->next;
    node->destroy(node);
  }
}

// Between the runtime's own two (.CRT$XLC, .CRT$XLD), the second of which
// frees the thread_local memory.
extern "C" __attribute__((section(".CRT$XLCX"), used))
const PIMAGE_TLS_CALLBACK xe_thread_object_callback = ThreadObjectCallback;

}  // namespace xe

#endif  // __MINGW32__
