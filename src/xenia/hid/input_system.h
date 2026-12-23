/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_HID_INPUT_SYSTEM_H_
#define XENIA_HID_INPUT_SYSTEM_H_

#include <bitset>
#include <memory>
#include <vector>

#include "xenia/base/mutex.h"
#include "xenia/hid/input.h"
#include "xenia/hid/input_driver.h"
#include "xenia/hid/portal/portal.h"
#include "xenia/xbox.h"

#include "libretro/core_input_slots.h"

namespace xe {
namespace hid {

// The console's four controller slots, each fed by one port of a driver. Which
// driver feeds which slot is settled when the driver is added and does not
// change: there is no device list to bind from and nothing to reconcile.
class InputSystem {
 public:
  InputSystem();
  ~InputSystem();

  X_STATUS Setup();

  // The driver feeds the slots it has ports for that no earlier driver took.
  void AddDriver(std::unique_ptr<InputDriver> driver);

  X_RESULT GetCapabilities(uint32_t user_index, uint32_t flags,
                           X_INPUT_CAPABILITIES* out_caps);
  X_RESULT GetState(uint32_t user_index, uint32_t flags,
                    X_INPUT_STATE* out_state);
  X_RESULT SetState(uint32_t user_index, X_INPUT_VIBRATION* vibration);
  X_RESULT GetKeystroke(uint32_t user_index, uint32_t flags,
                        X_INPUT_KEYSTROKE* out_keystroke);

  const std::bitset<XUserMaxUserCount> GetConnectedSlots() const {
    return std::bitset<XUserMaxUserCount>(slots_.connected);
  }

  uint32_t GetLastUsedSlot() const { return slots_.last_used; }

  Portal* GetPortal() { return portal_.get(); }

  std::unique_lock<xe_unlikely_mutex> lock();

 private:
  void UpdateUsedSlot(InputDriver* driver, uint8_t slot, bool connected);

  std::vector<std::unique_ptr<InputDriver>> drivers_;
  std::unique_ptr<Portal> portal_;

  // The driver behind each slot, null for none; it is asked by slot number.
  InputDriver* slot_drivers_[XUserMaxUserCount] = {};
  xe_input_slots slots_;

  xe_unlikely_mutex lock_;
};

}  // namespace hid
}  // namespace xe

#endif  // XENIA_HID_INPUT_SYSTEM_H_
