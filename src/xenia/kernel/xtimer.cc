/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xtimer.h"

#include <new>

#include "libretro/core_clock.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_threading.h"
#include "xenia/kernel/xthread.h"

namespace xe {
namespace kernel {

XTimer::XTimer(KernelState* kernel_state, bool host_object)
    : XObject(kernel_state, kObjectType, host_object) {
  retro_atomic_ptr_init(&setting_, nullptr);
  retro_atomic_ptr_init(&spare_, nullptr);
}

XTimer::~XTimer() {
  End(TakeSetting(&setting_));
  Free(TakeSetting(&spare_));
}

void XTimer::Initialize(uint32_t timer_type) {
  // NotificationTimer, or else SynchronizationTimer.
  assert_true(timer_type <= 1);
  signal_.Initialize(timer_type == 0, false);
}

void XTimer::InitializeNative(void* native_ptr,
                              const X_DISPATCH_HEADER* header) {
  Initialize(header->type == X_OBJECT_TYPES::TimerSynchronizationObject ? 1
                                                                        : 0);
  SetNativePointer(memory()->HostToGuestVirtual(native_ptr), true);
}

void XTimer::CancelAll(KernelState* kernel_state) {
  for (auto& timer : kernel_state->object_table()->GetObjectsByType<XTimer>()) {
    timer->Cancel();
  }
  // One can be without a handle and held by a guest thread that never gets to
  // let go of it.
  xe::threading::DisarmAllTimers();
}

X_STATUS XTimer::SetTimer(int64_t due_time, uint32_t period_ms,
                          uint32_t routine, uint32_t routine_arg, bool resume,
                          uint32_t dpc) {
  // The console expires timers only on its 1 ms clock tick and counts a
  // relative due time from the last tick. An expiry rounds up to a tick and one
  // already due at the last tick fires at once.
  constexpr uint64_t kClockTick = 10000;
  const uint64_t now = xe_guest_system_time();
  const uint64_t last_tick = now - now % kClockTick;
  const uint64_t due = due_time < 0
                           ? last_tick + (0 - static_cast<uint64_t>(due_time))
                           : static_cast<uint64_t>(due_time);
  uint64_t expiry = now;
  if (due > last_tick) {
    expiry = (due + kClockTick - 1) / kClockTick * kClockTick;
  }
  // A date long past is now.
  const uint64_t delay = expiry > now ? expiry - now : 0;

  // The previous expiry must not be able to queue the APC while it is reused.
  End(TakeSetting(&setting_));
  // KeSetTimer clears the signal state.
  signal_.Reset();

  Setting* setting = TakeSetting(&spare_);
  if (!setting && !(setting = new (std::nothrow) Setting)) {
    return X_STATUS_NO_MEMORY;
  }
  setting->timer = this;
  if (routine) {
    if (!setting->apc) {
      setting->apc = memory()->SystemHeapAlloc(XAPC::kSize);
      if (!setting->apc) {
        Free(setting);
        return X_STATUS_NO_MEMORY;
      }
    }
    setting->apc_thread = retain_object(XThread::GetCurrentThread());
    xboxkrnl::xeKeInitializeApc(memory()->TranslateVirtual<XAPC*>(setting->apc),
                                setting->apc_thread->guest_object(),
                                XAPC::kOwnedKernelRoutine, 0, routine, 1,
                                routine_arg);
  }
  setting->dpc = dpc;
  setting->periodic = period_ms != 0;
  // Rounded up, so that it is never early.
  setting->host = xe::threading::QueueTimer(
      [](void* context) {
        auto* const due = static_cast<const Setting*>(context);
        due->timer->Expire(*due);
      },
      setting, int64_t(delay / 10 + (delay % 10 != 0)),
      int64_t(period_ms) * 1000);
  const bool set = bool(setting->host);
  // Another thread can have set it meanwhile. The last one counts.
  End(static_cast<Setting*>(retro_atomic_exchange_ptr(&setting_, setting)));

  if (resume) {
    XThread::SetLastError(X_ERROR_NOT_SUPPORTED);
    return X_STATUS_TIMER_RESUME_IGNORED;
  }

  return set ? X_STATUS_SUCCESS : X_STATUS_UNSUCCESSFUL;
}

void XTimer::Expire(const Setting& setting) {
  if (const uint32_t native = guest_object()) {
    // Signal the guest KTIMER. A one-shot expiry also leaves the timer queue.
    // Before anyone is woken, who may look at it or set it again.
    auto header = memory()->TranslateVirtual<X_DISPATCH_HEADER*>(native);
    header->signal_state = 1;
    if (!setting.periodic) {
      header->inserted = 0;
    }
  }
  // Signal and unwait cooperative waiters, as the timer DPC does.
  signal_.Set();
  if (setting.dpc || setting.apc_thread) {
    // The time it expired at is the system arguments of either.
    const uint64_t time = xe_guest_system_time();
    const uint32_t low = uint32_t(time), high = uint32_t(time >> 32);
    if (setting.dpc) {
      kernel_state()->QueueDpc(setting.dpc, low, high);
    }
    if (setting.apc_thread) {
      // Its routine is executed on the thread that set the timer.
      setting.apc_thread->InsertOwnedApc(setting.apc, low, high);
    }
  }
  WakeCooperativeWaiters();
}

X_STATUS XTimer::Cancel() {
  End(TakeSetting(&setting_));
  return X_STATUS_SUCCESS;
}

void XTimer::End(Setting* setting) {
  if (!setting) {
    return;
  }
  setting->host.Disarm();
  setting->host = xe::threading::TimerRef();
  if (setting->apc_thread) {
    setting->apc_thread->RemoveOwnedApc(setting->apc);
    setting->apc_thread.reset();
  }
  Free(static_cast<Setting*>(retro_atomic_exchange_ptr(&spare_, setting)));
}

void XTimer::Free(Setting* setting) {
  if (setting) {
    memory()->SystemHeapFree(setting->apc);
    delete setting;
  }
}

}  // namespace kernel
}  // namespace xe
