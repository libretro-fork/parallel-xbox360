/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/logging.h"

#include <cstdlib>
#include <cstring>

#include "xenia/hid/input_system.h"

#include "xenia/base/cvar.h"
#include "xenia/base/profiling.h"
#include "xenia/hid/input_driver.h"
#include "xenia/kernel/util/shim_utils.h"

#ifdef XE_PLATFORM_WIN32
#include "xenia/hid/portal/hardware_portal.h"
#endif  // XE_PLATFORM_WIN32

namespace xe {
namespace hid {

DEFINE_bool(vibration, true, "Toggle controller vibration.", "HID");

DEFINE_double(left_stick_deadzone_percentage, 0.0,
              "Defines deadzone level for left stick. Allowed range [0.0-1.0].",
              "HID");
DEFINE_double(
    right_stick_deadzone_percentage, 0.0,
    "Defines deadzone level for right stick. Allowed range [0.0-1.0].", "HID");

InputSystem::InputSystem() {
  xe_input_slots_init(&slots_);
#ifdef XE_PLATFORM_WIN32
  portal_ = std::make_unique<HardwarePortal>();
#endif  // XE_PLATFORM_WIN32
}

InputSystem::~InputSystem() = default;

X_STATUS InputSystem::Setup() { return X_STATUS_SUCCESS; }

void InputSystem::AddDriver(std::unique_ptr<InputDriver> driver) {
  const uint32_t ports = driver->controller_ports();
  for (uint32_t slot = 0; slot < XUserMaxUserCount && slot < ports; ++slot) {
    if (!slot_drivers_[slot]) {
      slot_drivers_[slot] = driver.get();
    }
  }
  drivers_.push_back(std::move(driver));
}

void InputSystem::UpdateUsedSlot(InputDriver* driver, uint8_t slot,
                                 bool connected) {
  if (slot == XUserIndexAny) {
    XELOGW("{} received requrest for slot any! Unsupported", __func__);
    return;
  }

  // Do not report passthrough as a controller.
  if (driver && driver->GetInputType() == InputType::Keyboard) {
    return;
  }

  if (!xe_input_slots_mark(&slots_, slot, connected)) {
    // No state change, so nothing to do.
    return;
  }

  if (connected) {
    XELOGI("New controller connected to slot {}.", slot);
  } else {
    XELOGI("Controller disconnected from slot {}.", slot);
  }

  if (kernel::kernel_state()) {
    kernel::kernel_state()->BroadcastNotification(
        kXNotificationSystemInputDevicesChanged, 0);
  }

  if (driver) {
    X_INPUT_CAPABILITIES capabilities = {};
    const X_RESULT result = driver->GetCapabilities(slot, 0, &capabilities);
    if (result != X_STATUS_SUCCESS) {
      return;
    }

    // Kept as the unsigned 16 bits they are.
    uint16_t* travel = slots_.travel[slot];
    travel[0] = uint16_t(int16_t(capabilities.gamepad.thumb_lx));
    travel[1] = uint16_t(int16_t(capabilities.gamepad.thumb_ly));
    travel[2] = uint16_t(int16_t(capabilities.gamepad.thumb_rx));
    travel[3] = uint16_t(int16_t(capabilities.gamepad.thumb_ry));
  }
}

X_RESULT InputSystem::GetCapabilities(uint32_t user_index, uint32_t flags,
                                      X_INPUT_CAPABILITIES* out_caps) {
  SCOPE_profile_cpu_f("hid");
  if (user_index >= XUserMaxUserCount) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  InputDriver* driver = slot_drivers_[user_index];
  if (!driver || (flags & driver->GetInputType()) == 0) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  return driver->GetCapabilities(user_index, flags, out_caps);
}

X_RESULT InputSystem::GetState(uint32_t user_index, uint32_t flags,
                               X_INPUT_STATE* out_state) {
  SCOPE_profile_cpu_f("hid");
  if (user_index >= XUserMaxUserCount) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  InputDriver* driver = slot_drivers_[user_index];
  if (driver) {
    // Wrong device type for this slot is not a disconnect.
    if ((flags & driver->GetInputType()) == 0) {
      return X_ERROR_DEVICE_NOT_CONNECTED;
    }
    X_RESULT r = driver->GetState(user_index, out_state);
    if (r == X_ERROR_SUCCESS) {
      UpdateUsedSlot(driver, uint8_t(user_index), true);
      // Each stick's dead zone, in the host's byte order and back.
      X_INPUT_GAMEPAD& gamepad = out_state->gamepad;
      const uint16_t* travel = slots_.travel[user_index];
      int16_t x = gamepad.thumb_lx, y = gamepad.thumb_ly;
      xe_input_dead_zone(&x, &y, travel[0], travel[1],
                         cvars::left_stick_deadzone_percentage);
      gamepad.thumb_lx = x;
      gamepad.thumb_ly = y;
      x = gamepad.thumb_rx;
      y = gamepad.thumb_ry;
      xe_input_dead_zone(&x, &y, travel[2], travel[3],
                         cvars::right_stick_deadzone_percentage);
      gamepad.thumb_rx = x;
      gamepad.thumb_ry = y;
      if (gamepad.buttons != 0) {
        slots_.last_used = user_index;
      }
      return r;
    }
  }
  UpdateUsedSlot(nullptr, uint8_t(user_index), false);
  return X_ERROR_DEVICE_NOT_CONNECTED;
}

X_RESULT InputSystem::SetState(uint32_t user_index,
                               X_INPUT_VIBRATION* vibration) {
  SCOPE_profile_cpu_f("hid");
  if (user_index >= XUserMaxUserCount) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  InputDriver* driver = slot_drivers_[user_index];
  if (!driver) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  // With vibration switched off the motors are told to stop.
  X_INPUT_VIBRATION modified_vibration = *vibration;
  if (!cvars::vibration) {
    modified_vibration.left_motor_speed = 0;
    modified_vibration.right_motor_speed = 0;
  }
  return driver->SetState(user_index, &modified_vibration);
}

X_RESULT InputSystem::GetKeystroke(uint32_t user_index, uint32_t flags,
                                   X_INPUT_KEYSTROKE* out_keystroke) {
  SCOPE_profile_cpu_f("hid");

  bool any_connected = false;
  auto try_driver = [&](InputDriver* driver, uint8_t driver_slot) -> X_RESULT {
    X_RESULT r = driver->GetKeystroke(driver_slot, flags, out_keystroke);
    if (r == X_ERROR_INVALID_PARAMETER || r == X_ERROR_DEVICE_NOT_CONNECTED) {
      return r;
    }
    any_connected = true;
    if (r == X_ERROR_SUCCESS) {
      slots_.last_used = user_index;
      // Drivers stamp their own slot. The title expects the user it asked for.
      out_keystroke->user_index = static_cast<uint8_t>(user_index);
    }
    return r;
  };

  // The driver behind this slot.
  if (user_index < XUserMaxUserCount) {
    InputDriver* driver = slot_drivers_[user_index];
    if (driver && (flags & driver->GetInputType()) != 0) {
      X_RESULT r = try_driver(driver, uint8_t(user_index));
      if (r == X_ERROR_SUCCESS) {
        return r;
      }
    }
  }

  // Passthrough fallback: Keyboard-type drivers feed all slots in parallel
  // and are behind none of them.
  if (flags & InputType::Keyboard) {
    for (auto& driver : drivers_) {
      if (driver->GetInputType() != InputType::Keyboard) {
        continue;
      }
      X_RESULT r = try_driver(driver.get(), static_cast<uint8_t>(user_index));
      if (r == X_ERROR_SUCCESS) {
        return r;
      }
    }
  }

  return any_connected ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
}

std::unique_lock<xe_unlikely_mutex> InputSystem::lock() {
  return std::unique_lock<xe_unlikely_mutex>{lock_};
}

}  // namespace hid
}  // namespace xe
