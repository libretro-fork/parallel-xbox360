/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/threading.h"

#if !XE_PLATFORM_WIN32
#include <pthread.h>
#endif

namespace xe {
namespace threading {

uint32_t logical_processor_count() {
  static uint32_t value = 0;
  if (!value) {
    value = std::thread::hardware_concurrency();
  }
  return value;
}

// Before main() or the end of loading, and so before anyone waits.
static const bool waits_started = [] {
  xe_waitables_start();
#if !XE_PLATFORM_WIN32 && !XE_PLATFORM_ANDROID
  // Where a thread that Terminate() was called for ends.
  xe_waitable_before_sleep = pthread_testcancel;
#endif
  return true;
}();

thread_local uint32_t current_thread_id_ = UINT_MAX;
void set_current_thread_id(uint32_t id) { current_thread_id_ = id; }

}  // namespace threading
}  // namespace xe
