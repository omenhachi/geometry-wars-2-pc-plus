// Compatibility: the one use PC Plus makes of 0.10's input system, rumble::Shutdown stopping the motors, on 0.12's
// IInputSystem::SetVibration. The app makes one InputSystem around its input and passes it in.
#pragma once
#include <cstdint>

#include <rex/hid/input_system.h>
#include <rex/input/input.h>

namespace rex::system {
class IInputSystem {
 public:
  virtual ~IInputSystem() = default;
};
}  // namespace rex::system

namespace rex::input {
class InputSystem final : public rex::system::IInputSystem {
 public:
  explicit InputSystem(rex::hid::IInputSystem& input) : input_(input) {}
  void SetState(uint32_t user, X_INPUT_VIBRATION* vibration) {
    rex::hid::PadVibration motors{uint16_t(vibration->left_motor_speed), uint16_t(vibration->right_motor_speed)};
    (void)input_.SetVibration(user, motors);
  }

 private:
  rex::hid::IInputSystem& input_;
};
}  // namespace rex::input
