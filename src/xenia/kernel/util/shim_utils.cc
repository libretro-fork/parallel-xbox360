/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/util/shim_utils.h"

#include "xenia/base/thread_object.h"
#include "xenia/kernel/xthread.h"
namespace xe {
namespace kernel {
namespace shim {

StringBuffer* thread_local_string_buffer() {
  return &xe::ThreadObject<StringBuffer>();
}

XThread* ContextParam::CurrentXThread() const {
  return XThread::GetCurrentThread();
}

}  // namespace shim
}  // namespace kernel
}  // namespace xe
