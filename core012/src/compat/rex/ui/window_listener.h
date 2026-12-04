// Compatibility: the part of 0.10's window input listeners PC Plus uses (the cheat menu's F10 and Escape), fed by
// 0.12's input events through window_host_012.cpp. The game window is the one Window, Window::Game().
#pragma once

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <utility>
#include <vector>

#include <rex/ui/virtual_key.h>

namespace rex::ui {

class Window;

class KeyEvent {
 public:
  KeyEvent(Window* target, VirtualKey key, bool prev_state) : target_(target), key_(key), prev_state_(prev_state) {}
  Window* target() const { return target_; }
  VirtualKey virtual_key() const { return key_; }
  bool prev_state() const { return prev_state_; }  // held already: an auto repeat
  void set_handled(bool handled) { handled_ = handled; }
  bool is_handled() const { return handled_; }

 private:
  Window* target_;
  VirtualKey key_;
  bool prev_state_;
  bool handled_ = false;
};

class WindowInputListener {
 public:
  virtual ~WindowInputListener() = default;
  virtual void OnKeyDown(KeyEvent&) {}
  virtual void OnKeyUp(KeyEvent&) {}
};

class WindowListener {
 public:
  virtual ~WindowListener() = default;
};

class Window {
 public:
  static Window& Game() {
    static Window window;
    return window;
  }
  // Higher z-orders hear a key first; a listener that handles it stops it there, as in 0.10.
  void AddInputListener(WindowInputListener* listener, size_t z_order) {
    std::lock_guard lock(mutex_);
    listeners_.emplace_back(z_order, listener);
    std::stable_sort(listeners_.begin(), listeners_.end(), [](auto& a, auto& b) { return a.first > b.first; });
  }
  void RemoveInputListener(WindowInputListener* listener) {
    std::lock_guard lock(mutex_);
    std::erase_if(listeners_, [listener](auto& entry) { return entry.second == listener; });
  }
  // Returns whether a listener handled the key.
  bool DispatchKey(VirtualKey key, bool down, bool repeat) {
    std::vector<std::pair<size_t, WindowInputListener*>> listeners;
    {
      std::lock_guard lock(mutex_);
      listeners = listeners_;
    }
    KeyEvent event(this, key, repeat);
    for (auto& [z, listener] : listeners) {
      down ? listener->OnKeyDown(event) : listener->OnKeyUp(event);
      if (event.is_handled()) break;
    }
    return event.is_handled();
  }

 private:
  std::mutex mutex_;
  std::vector<std::pair<size_t, WindowInputListener*>> listeners_;
};

}  // namespace rex::ui
