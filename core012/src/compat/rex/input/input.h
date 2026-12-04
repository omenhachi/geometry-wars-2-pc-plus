// Compatibility: 0.10's rex::input names for the XInput structures, which 0.12 keeps in rex::xam.
#pragma once
#include <rex/xam/input.h>
namespace rex::input {
using rex::xam::X_INPUT_GAMEPAD;
using rex::xam::X_INPUT_STATE;
using rex::xam::X_INPUT_VIBRATION;
}  // namespace rex::input
