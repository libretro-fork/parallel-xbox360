/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xsemaphore.h"

#include "xenia/base/byte_stream.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/memory.h"

namespace xe {
namespace kernel {

XSemaphore::XSemaphore(KernelState* kernel_state, bool host_object)
    : XObject(kernel_state, kObjectType, host_object) {}

XSemaphore::~XSemaphore() = default;

bool XSemaphore::Initialize(int32_t initial_count, int32_t maximum_count) {
  CreateNative(sizeof(X_KSEMAPHORE));
  auto* ksem = memory()->TranslateVirtual<X_KSEMAPHORE*>(guest_object());
  // Don't touch header.wait_list: SetNativePointer stashes the handle there.
  ksem->header.type = X_OBJECT_TYPES::SemaphoreObject;
  ksem->header.signal_state = initial_count;
  set_host_count(initial_count);
  ksem->limit = maximum_count;

  maximum_count_ = maximum_count;
  return semaphore_.Initialize(initial_count, maximum_count);
}

bool XSemaphore::InitializeNative(void* native_ptr,
                                  const X_DISPATCH_HEADER* header) {
  auto semaphore = reinterpret_cast<X_KSEMAPHORE*>(native_ptr);
  maximum_count_ = semaphore->limit;
  set_host_count(static_cast<int32_t>(semaphore->header.signal_state));
  if (!semaphore_.Initialize(host_count(), int32_t(maximum_count_))) {
    return false;
  }
  SetNativePointer(memory()->HostToGuestVirtual(native_ptr), true);
  return true;
}

bool XSemaphore::ReleaseSemaphore(int32_t release_count,
                                  int32_t* out_previous_count) {
  int32_t previous_count = 0;
  bool success = false;
  {
    auto global_lock = global_critical_region_.Acquire();
    success = semaphore_.Release(release_count, &previous_count);
    if (success) {
      set_host_count(host_count() + release_count);
      memory()
          ->TranslateVirtual<X_KSEMAPHORE*>(guest_object())
          ->header.signal_state = host_count();
    }
  }
  if (out_previous_count) {
    *out_previous_count = previous_count;
  }
  if (success) {
    WakeCooperativeWaiters();
  }
  return success;
}

void XSemaphore::CooperativeWaitBegin(XThread* thread) { waiters_.Add(thread); }

bool XSemaphore::CooperativeWaitEnd(XThread* thread) {
  return waiters_.Remove(thread);
}

bool XSemaphore::CooperativeMayAcquire(XThread* thread) {
  return waiters_.MayAcquire(thread);
}

void XSemaphore::WaitCallback() {
  auto global_lock = global_critical_region_.Acquire();
  set_host_count(host_count() - 1);
  memory()
      ->TranslateVirtual<X_KSEMAPHORE*>(guest_object())
      ->header.signal_state = host_count();
}

void XSemaphore::SyncFromGuest() {
  if (!guest_object()) {
    return;
  }
  // The same nearly always, see XEvent::SyncFromGuest.
  if (static_cast<int32_t>(memory()
                               ->TranslateVirtual<X_KSEMAPHORE*>(guest_object())
                               ->header.signal_state) == host_count()) {
    return;
  }
  bool released = false;
  {
    auto global_lock = global_critical_region_.Acquire();
    auto& signal_state = memory()
                             ->TranslateVirtual<X_KSEMAPHORE*>(guest_object())
                             ->header.signal_state;
    int32_t guest_count = static_cast<int32_t>(signal_state);
    if (guest_count == host_count()) {
      return;
    }
    // The header only holds what this kernel last put there, so anything else
    // came from the guest, such as an in-place re-initialize.
    if (guest_count > host_count()) {
      int32_t delta = guest_count - host_count();
      if (!semaphore_.Release(delta, nullptr)) {
        return;  // over the limit, leave the host count alone
      }
      set_host_count(host_count() + delta);
      released = true;
    } else {
      // Take back permits the guest dropped, never blocking for one a waiter
      // already claimed.
      int32_t delta = host_count() - guest_count;
      int32_t drained = 0;
      while (drained < delta && xe::threading::Wait(&semaphore_, false, 0) ==
                                    xe::threading::WaitResult::kSuccess) {
        ++drained;
      }
      set_host_count(host_count() - drained);
    }
    signal_state = host_count();
  }
  if (released) {
    WakeCooperativeWaiters();
  }
}

bool XSemaphore::Save(ByteStream* stream) {
  if (!SaveObject(stream)) {
    return false;
  }

  // Get the free number of slots from the semaphore.
  uint32_t free_count = 0;
  while (threading::Wait(&semaphore_, false, 0) ==
         threading::WaitResult::kSuccess) {
    free_count++;
  }

  XELOGD("XSemaphore {:08X} (count {}/{})", handle(), free_count,
         maximum_count_);

  // Restore the semaphore back to its previous count.
  semaphore_.Release(free_count, nullptr);

  stream->Write(maximum_count_);
  stream->Write(free_count);

  return true;
}

object_ref<XSemaphore> XSemaphore::Restore(KernelState* kernel_state,
                                           ByteStream* stream) {
  auto sem = new XSemaphore(nullptr);
  sem->kernel_state_ = kernel_state;

  if (!sem->RestoreObject(stream)) {
    return nullptr;
  }

  sem->maximum_count_ = stream->Read<uint32_t>();
  auto free_count = stream->Read<uint32_t>();
  XELOGD("XSemaphore {:08X} (count {}/{})", sem->handle(), free_count,
         sem->maximum_count_);

  if (!sem->semaphore_.Initialize(int32_t(free_count),
                                  int32_t(sem->maximum_count_))) {
    return nullptr;
  }
  sem->set_host_count(static_cast<int32_t>(free_count));

  return object_ref<XSemaphore>(sem);
}

}  // namespace kernel
}  // namespace xe
