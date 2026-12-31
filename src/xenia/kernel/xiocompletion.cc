/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xiocompletion.h"

#include <limits>

#include "libretro/core_clock.h"
#include "xenia/base/logging.h"
#include "xenia/base/mutex.h"

namespace xe {
namespace kernel {

XIOCompletion::XIOCompletion(KernelState* kernel_state)
    : XObject(kernel_state, kObjectType) {}

XIOCompletion::~XIOCompletion() = default;

void XIOCompletion::QueueNotification(const IONotification& notification) {
  {
    auto global_lock = xe::global_critical_region::AcquireDirect();
    if (!notifications_.Push(notification)) {
      XELOGE("XIOCompletion: no memory for a notification");
      return;
    }
    pending_.Set();
  }
  WakeCooperativeWaiters();
}

bool XIOCompletion::Take(IONotification* notify) {
  auto global_lock = xe::global_critical_region::AcquireDirect();
  if (!notifications_.Pop(notify)) {
    return false;
  }
  if (!notifications_.count()) {
    pending_.Reset();
  }
  return true;
}

bool XIOCompletion::WaitForNotification(int64_t wait_ticks,
                                        IONotification* notify) {
  const bool forever = wait_ticks == std::numeric_limits<int64_t>::min();
  // From now on a date, so that a wait that starts over ends when the first
  // would have.
  uint64_t due = uint64_t(wait_ticks);
  if (wait_ticks < 0 && !forever) {
    due = xe_guest_system_time() + (0 - due);
  }
  constexpr uint32_t kWaitReasonQueue = 15;
  // A wait takes nothing: somebody else can have been here first.
  while (!Take(notify)) {
    if (Wait(kWaitReasonQueue, 1, 0, forever ? nullptr : &due) !=
        X_STATUS_SUCCESS) {
      return false;
    }
  }
  return true;
}

}  // namespace kernel
}  // namespace xe
