/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_HOST_SIGNAL_H_
#define XENIA_KERNEL_HOST_SIGNAL_H_

#include "xenia/base/threading.h"
#include "xenia/kernel/xobject.h"

namespace xe {
namespace kernel {

// An event of the host's that a guest thread waits on, which lets one wait
// through for each time it is set. The title has no event for it, so setting it
// takes no lock and can be done from a timer.
class HostSignal : public XObject {
 public:
  static const XObject::Type kObjectType = XObject::Type::Signal;

  explicit HostSignal(KernelState* kernel_state)
      : XObject(kernel_state, kObjectType, true) {}

  void Set(uint32_t priority_increment) {
    set_priority_increment(priority_increment);
    event_.Set();
    WakeCooperativeWaiters();
  }
  void Reset() { event_.Reset(); }

 protected:
  xe::threading::WaitHandle* GetWaitHandle() override { return &event_; }

 private:
  xe::threading::Event event_{false, false};
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_HOST_SIGNAL_H_
