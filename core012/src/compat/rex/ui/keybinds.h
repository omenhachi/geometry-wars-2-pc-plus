// Compatibility: 0.10's named key binds (F2 frame counter, F5 results, F8/F9 test keys) on 0.12. Each keeps its default
// key; window_host_012.cpp calls DispatchBind on a key press (not a repeat), on the UI thread, as 0.10 ran them.
#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/input_keys.h>

namespace rex::ui {

namespace bind_detail {
struct Bind {
  std::string name;
  rex::VirtualKey key;
  std::function<void()> fn;
};
inline std::mutex& Mutex() {
  static std::mutex mutex;
  return mutex;
}
inline std::vector<Bind>& Binds() {
  static std::vector<Bind> binds;
  return binds;
}
// "F1" to "F24"; other names are not used by PC Plus.
inline rex::VirtualKey ParseKey(std::string_view name) {
  if (name.size() >= 2 && (name[0] == 'F' || name[0] == 'f')) {
    int n = 0;
    for (char c : name.substr(1)) {
      if (c < '0' || c > '9') return rex::VirtualKey::kNone;
      n = n * 10 + (c - '0');
    }
    if (n >= 1 && n <= 24) return static_cast<rex::VirtualKey>(0x70 + n - 1);
  }
  return rex::VirtualKey::kNone;
}
}  // namespace bind_detail

inline void RegisterBind(std::string_view name, std::string_view default_key, std::string_view,
                         std::function<void()> fn) {
  const rex::VirtualKey key = bind_detail::ParseKey(default_key);
  if (key == rex::VirtualKey::kNone) return;
  std::lock_guard lock(bind_detail::Mutex());
  bind_detail::Binds().push_back({std::string(name), key, std::move(fn)});
}

// Runs the bind on `key`, if any. Returns whether one ran.
inline bool DispatchBind(rex::VirtualKey key) {
  std::function<void()> fn;
  {
    std::lock_guard lock(bind_detail::Mutex());
    for (const auto& bind : bind_detail::Binds()) {
      if (bind.key == key) fn = bind.fn;
    }
  }
  if (!fn) return false;
  fn();
  return true;
}

}  // namespace rex::ui
