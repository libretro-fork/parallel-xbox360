/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XTIMER_H_
#define XENIA_KERNEL_XTIMER_H_

#include <retro_atomic.h>

#include "xenia/base/threading.h"
#include "xenia/kernel/xobject.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {

class XThread;

class XTimer : public XObject {
 public:
  static const XObject::Type kObjectType = XObject::Type::Timer;

  explicit XTimer(KernelState* kernel_state, bool host_object = false);
  ~XTimer() override;

  void Initialize(uint32_t timer_type);
  // Backs a KTIMER the guest initialized itself.
  void InitializeNative(void* native_ptr, const X_DISPATCH_HEADER* header);

  // |dpc| is the KDPC KeSetTimerEx passes, queued on each expiry.
  X_STATUS SetTimer(int64_t due_time, uint32_t period_ms, uint32_t routine,
                    uint32_t routine_arg, bool resume, uint32_t dpc = 0);
  X_STATUS Cancel();

  // Disarms every timer so none fires into a kernel being torn down.
  static void CancelAll(KernelState* kernel_state);

 protected:
  xe::threading::WaitHandle* GetWaitHandle() override { return &signal_; }

 private:
  // The timer as it was set once: the host's timer and what its expiry does.
  // Whoever takes it out of |setting_| ends it, so no two do.
  struct Setting {
    XTimer* timer = nullptr;
    xe::threading::TimerRef host;
    bool periodic = false;
    uint32_t dpc = 0;
    // Reused across expiries like the KAPC a KTIMER embeds.
    uint32_t apc = 0;
    object_ref<XThread> apc_thread;
  };
  Setting* TakeSetting(retro_atomic_ptr_t* from) {
    return static_cast<Setting*>(retro_atomic_exchange_ptr(from, nullptr));
  }
  // Waits for an expiry that runs, which takes no lock its callers can hold.
  void End(Setting* setting);
  void Free(Setting* setting);
  // On the timer queue's thread.
  void Expire(const Setting& setting);

  // Set by the expiry, so a waiter it wakes finds it signaled.
  xe::threading::Event signal_{true, false};
  retro_atomic_ptr_t setting_;
  retro_atomic_ptr_t spare_;  // one that ended, for the next
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XTIMER_H_
