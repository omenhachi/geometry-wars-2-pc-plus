// Compatibility: 0.10's stick and trigger thresholds for controller activity (cursor_input.h), with the same values.
#pragma once
#include <cstdint>

#include <rex/input/input.h>
#include <rex/types.h>

namespace rex {
// 0.10's be<T> read its value with get(); 0.12's BE<T> converts instead. This takes a BE<T> and reads it either way.
template <typename T>
struct be {
  be(BE<T> value) : value_(static_cast<T>(value)) {}
  T get() const { return value_; }
  operator T() const { return value_; }

 private:
  T value_;
};
}  // namespace rex

namespace rex::input {
constexpr int32_t kThumbDeadzone = 7849;
constexpr uint8_t kTriggerThreshold = 30;
}  // namespace rex::input
