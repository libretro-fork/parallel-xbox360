/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XIOCOMPLETION_H_
#define XENIA_KERNEL_XIOCOMPLETION_H_

#include "xenia/base/fifo.h"
#include "xenia/base/threading.h"
#include "xenia/kernel/xobject.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {

class XIOCompletion : public XObject {
 public:
  static const XObject::Type kObjectType = XObject::Type::IOCompletion;

  explicit XIOCompletion(KernelState* kernel_state);
  ~XIOCompletion() override;

  struct IONotification {
    uint32_t key_context;
    uint32_t apc_context;
    uint32_t status;
    uint32_t num_bytes;
  };

  void QueueNotification(const IONotification& notification);

  // Returns true if the wait ended because a notification was received.
  // |wait_ticks| is as a kernel wait has it, or the least there is: forever.
  bool WaitForNotification(int64_t wait_ticks, IONotification* notify);

 protected:
  xe::threading::WaitHandle* GetWaitHandle() override { return &pending_; }
  // One is woken for each, in the order they came.
  bool HasCooperativeWaiters() const override { return true; }
  void CooperativeWaitBegin(XThread* thread) override { waiters_.Add(thread); }
  bool CooperativeWaitEnd(XThread* thread) override {
    return waiters_.Remove(thread);
  }
  bool CooperativeMayAcquire(XThread* thread) override {
    return waiters_.MayAcquire(thread);
  }

 private:
  // Under the global critical region, as the console has them under that of its
  // dispatcher. |pending_| is set for as long as there is one.
  bool Take(IONotification* notify);
  xe::Fifo<IONotification> notifications_;
  threading::Event pending_{true, false};
  CooperativeWaiterFifo waiters_;
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XIOCOMPLETION_H_
