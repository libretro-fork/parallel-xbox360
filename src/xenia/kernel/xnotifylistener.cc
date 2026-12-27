/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xnotifylistener.h"

#include "xenia/base/assert.h"
#include "xenia/base/byte_stream.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/kernel_state.h"

namespace xe {
namespace kernel {

XNotifyListener::XNotifyListener(KernelState* kernel_state)
    : XObject(kernel_state, kObjectType) {}

XNotifyListener::~XNotifyListener() {
  kernel_state_->UnregisterNotifyListener(this);
}

void XNotifyListener::Initialize(uint64_t mask, uint32_t is_system,
                                 uint32_t max_version) {
  assert_false(wait_handle_);

  wait_handle_ = xe::threading::Event::CreateManualResetEvent(false);
  assert_not_null(wait_handle_);
  mask_ = mask;
  is_system_ = is_system;
  max_version_ = max_version;

  kernel_state_->RegisterNotifyListener(this);
}

void XNotifyListener::EnqueueNotification(XNotificationID id, uint32_t data) {
  auto key = XNotificationKey(id);
  // Ignore if the notification doesn't match our mask.
  if ((mask_ & uint64_t(1ULL << key.mask_index)) == 0) {
    return;
  }
  // Ignore if the notification is too new.
  if (key.version > max_version_) {
    return;
  }
  auto global_lock = global_critical_region_.Acquire();
  if (notifications_.Push({id, data})) {
    wait_handle_->Set();
  }
}

bool XNotifyListener::DequeueNotification(XNotificationID* out_id,
                                          uint32_t* out_data) {
  auto global_lock = global_critical_region_.Acquire();
  Notification notification;
  if (!notifications_.Pop(&notification)) {
    return false;
  }
  *out_id = notification.id;
  *out_data = notification.data;
  if (!notifications_.count()) {
    wait_handle_->Reset();
  }
  return true;
}

bool XNotifyListener::DequeueNotification(XNotificationID id,
                                          uint32_t* out_data) {
  auto global_lock = global_critical_region_.Acquire();
  const uint32_t index = notifications_.Find(id);
  if (index == notifications_.count()) {
    return false;
  }
  *out_data = notifications_[index].data;
  notifications_.Remove(index);
  if (!notifications_.count()) {
    wait_handle_->Reset();
  }
  return true;
}

bool XNotifyListener::Save(ByteStream* stream) {
  SaveObject(stream);

  stream->Write(mask_);
  stream->Write(is_system_);
  stream->Write(max_version_);
  stream->Write<uint32_t>(notifications_.count());
  for (uint32_t i = 0; i < notifications_.count(); ++i) {
    stream->Write<uint32_t>(notifications_[i].id);
    stream->Write<uint32_t>(notifications_[i].data);
  }

  return true;
}

object_ref<XNotifyListener> XNotifyListener::Restore(KernelState* kernel_state,
                                                     ByteStream* stream) {
  auto notify = new XNotifyListener(nullptr);
  notify->kernel_state_ = kernel_state;

  notify->RestoreObject(stream);

  auto mask = stream->Read<uint64_t>();
  auto is_system = stream->Read<uint32_t>();
  auto max_version = stream->Read<uint32_t>();
  notify->Initialize(mask, is_system, max_version);

  const uint32_t count = stream->Read<uint32_t>();
  if (count > stream->remaining() / sizeof(Notification)) {
    delete notify;
    return nullptr;
  }
  for (uint32_t i = 0; i < count; ++i) {
    Notification notification;
    notification.id = stream->Read<uint32_t>();
    notification.data = stream->Read<uint32_t>();
    notify->notifications_.Push(notification);
  }

  return object_ref<XNotifyListener>(notify);
}

}  // namespace kernel
}  // namespace xe
