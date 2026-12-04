// The game window on ReXGlue 0.12, in place of window_host.cpp (built on 0.10's window, listener and input activity
// classes, which 0.12 replaced). It keeps window_host.h's behaviour:
//  - each game frame (VdSwap) paces the frame limiter, services rumble, then counts the frame for the frame counter;
//  - the prompts follow the last deliberate input: a key press or a click selects the keyboard, a controller press
//    the pad, and moving the mouse alone changes nothing;
//  - the cursor hides as CursorHider (cursor_input.h) decides, through 0.12's pointer mode;
//  - F11 switches between window and fullscreen.
#include "window_host_012.h"

#include <atomic>
#include <string_view>
#include <algorithm>
#include <optional>
#include <chrono>
#include <cstdlib>
#include <string>
#include <vector>
#include <mutex>
#include <utility>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/window_listener.h>

#include "aim_camera.h"
#include "test_pad.h"
#include "launcher_cvars.h"
#include "aspect_ratio.h"
#include "cursor_input.h"
#include "frame_limiter.h"
#include "rumble.h"
#include "window_host.h"

namespace gw2 {
namespace {

std::atomic<rex::ui::IUISystem*> g_ui{nullptr};
std::atomic<rex::hid::IInputSystem*> g_input{nullptr};
rex::SettingsRegistry* g_settings = nullptr;
std::atomic<bool> g_prompt_keyboard{true};

std::mutex g_mutex;
FrameRateSampler g_sampler;
GuestFrameStats g_stats;

// UI thread only.
CursorHider g_cursor;
bool g_pointer_over_ui = false;
// Guest thread (VdSwap) only.
ControllerActivityFilter g_pad_filter;
uint32_t g_pad_packet = 0;

void UpdateCursor() {
  rex::ui::IUISystem* ui = g_ui.load(std::memory_order_acquire);
  rex::hid::IInputSystem* input = g_input.load(std::memory_order_acquire);
  if (!ui || !input) return;
  // As 1.5.1: the game is always in play here (the launcher is the 0.10 build's), and an overlay that takes the mouse
  // keeps the cursor.
  if (const auto visible = g_cursor.Update(true, ui->IsFocused(), g_pointer_over_ui, AimHidesCursor())) {
    input->SetPointerMode(*visible ? rex::PointerMode::kFree : rex::PointerMode::kHidden);
  }
}

void ToggleFullscreen() {
  rex::ui::IUISystem* ui = g_ui.load(std::memory_order_acquire);
  if (!ui || !g_settings) return;
  const bool fullscreen = !ui->GetSettings().fullscreen.Get();
  if (!g_settings->SetText(rex::SettingLayer::kRuntime, "ui.fullscreen", fullscreen ? "true" : "false")) {
    REXLOG_WARN("F11: could not switch to {}", fullscreen ? "fullscreen" : "a window");
  }
}

// A controller press, seen once per game frame: the prompts and the cursor follow the pad. Keys bound to the pad
// (hid.mnk_mode) change the same reading, so a reading taken while a key or mouse button is down is the keyboard's.
void ObservePad() {
  rex::hid::IInputSystem* input = g_input.load(std::memory_order_acquire);
  if (!input) return;
  auto reading = input->GetState(0);
  if (!reading || reading->packet == g_pad_packet) return;
  g_pad_packet = reading->packet;
  rex::input::X_INPUT_GAMEPAD gamepad{};
  gamepad.buttons = reading->state.buttons;
  gamepad.left_trigger = reading->state.left_trigger;
  gamepad.right_trigger = reading->state.right_trigger;
  gamepad.thumb_lx = reading->state.thumb_lx;
  gamepad.thumb_ly = reading->state.thumb_ly;
  gamepad.thumb_rx = reading->state.thumb_rx;
  gamepad.thumb_ry = reading->state.thumb_ry;
  if (!g_pad_filter.Update(gamepad) || input->IsAnyKeyDown() || input->IsAnyButtonDown()) return;
  g_prompt_keyboard.store(false, std::memory_order_relaxed);
  if (rex::ui::IUISystem* ui = g_ui.load(std::memory_order_acquire)) {
    ui->PostTask([] {
      g_cursor.ControllerInput();
      UpdateCursor();
    });
  }
}

// Tests only: the overlays act as if the window had focus, and gw2_test_pad's m<x>x<y>, lmb and lmbup entries move a
// pretend mouse and press its left button, through ImGui's own input queue (never the real cursor).
REXCVAR_DEFINE_BOOL(gw2_test_focused, false, "Test", "Act as if the window had focus (tests only)");

// 0.12 holds info lines until its buffer fills, so a log read while the game runs (by a player, or a test watching for
// "replay ended") can lag minutes behind. Flushed every two seconds from the frame hook.
void FlushLogNow() {
  static auto last = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::seconds(2)) return;
  last = now;
  rex::FlushLogging();
}

class WindowEvents final : public rex::ui::IUIEventListener {
 public:
  void OnUIEvent(const rex::ui::UIEvent&) override { UpdateCursor(); }
  void OnInputEvent(rex::InputEvent& event) override {
    using Type = rex::InputEvent::Type;
    switch (event.type) {
      case Type::kKeyUp:
        rex::ui::Window::Game().DispatchKey(event.key, false, false);
        break;
      case Type::kKeyDown:
        if (rex::ui::Window::Game().DispatchKey(event.key, true, event.repeat)) break;  // the cheat menu's keys
        if (event.repeat || event.key == rex::VirtualKey::kNone) break;
        if (event.key == rex::VirtualKey::kF11) {
          ToggleFullscreen();
          break;
        }
        if (rex::ui::DispatchBind(event.key)) break;  // F2 frame counter, F5 results and the test keys
        g_cursor.KeyboardInput();
        g_prompt_keyboard.store(true, std::memory_order_relaxed);
        break;
      case Type::kButtonDown:
        g_cursor.MouseButtonPressed();
        g_prompt_keyboard.store(true, std::memory_order_relaxed);
        break;
      case Type::kMotion:
        g_cursor.MouseMoved();
        break;
      case Type::kWheel:
        g_cursor.MouseWheelMoved();
        break;
      default:
        break;
    }
    UpdateCursor();
  }
};

WindowEvents g_events;
rex::ScopeGuard g_events_guard;

// ImGui overlays capture the mouse without telling the window, as in window_host.cpp.
class CursorSync final : public rex::ui::ImGuiDialog {
 public:
  explicit CursorSync(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    g_pointer_over_ui = io.WantCaptureMouse;
    UpdateCursor();
  }
};

}  // namespace

void ShowTitle012(std::optional<double> fps);

void AttachWindowHost012(rex::ui::IUISystem& ui, rex::hid::IInputSystem& input, rex::SettingsRegistry& settings) {
  g_settings = &settings;
  g_input.store(&input, std::memory_order_release);
  g_ui.store(&ui, std::memory_order_release);
  ShowTitle012(std::nullopt);
  g_events_guard = ui.AddEventListener(g_events);
}

void DetachWindowHost012() {
  g_events_guard = {};
  if (rex::hid::IInputSystem* input = g_input.exchange(nullptr)) input->SetPointerMode(rex::PointerMode::kFree);
  g_ui.store(nullptr, std::memory_order_release);
}

void CreateCursorSync(rex::ui::ImGuiDrawer* drawer) {
  new CursorSync(drawer);  // retained by the UI for the session
}

bool PromptsUseKeyboard() {
  return g_prompt_keyboard.load(std::memory_order_relaxed);
}

bool WindowFocused() {
  if (REXCVAR_GET(gw2_test_focused)) return true;  // tests only: the window is never really focused in a test
  rex::ui::IUISystem* ui = g_ui.load(std::memory_order_acquire);
  return ui && ui->IsFocused();
}

void* NativeWindowHandle() {
  rex::ui::IUISystem* ui = g_ui.load(std::memory_order_acquire);
  if (!ui) return nullptr;
  auto window = ui->GetNativeWindow();
  return window ? window->window : nullptr;
}

GuestFrameStats GetGuestFrameStats() {
  std::lock_guard lock(g_mutex);
  return g_stats;
}

// The window title, then the render size and frame rate when the player has those on, as the Classic engine's does. Set
// through ui.title on the UI thread, only when it changes.
std::string ComposeTitle012(std::optional<double> fps) {
  const int scale = std::max(1, std::atoi(rex::cvar::GetFlagByName(kRenderScaleKey).c_str()));
  const WindowSize render = RenderSize(ParseAspectRatio(REXCVAR_GET(gw2_aspect_ratio)), scale);
  return WindowTitle(REXCVAR_GET(gw2_show_render_resolution), render, REXCVAR_GET(gw2_show_fps), fps);
}

void ShowTitle012(std::optional<double> fps) {
  rex::ui::IUISystem* ui = g_ui.load(std::memory_order_acquire);
  if (!ui || !g_settings) return;
  ui->PostTask([title = ComposeTitle012(fps)] {
    static std::string shown;
    if (title == shown || !g_settings) return;
    shown = title;
    (void)g_settings->SetText(rex::SettingLayer::kRuntime, "ui.title", title);
  });
}

void CountGuestFrame012() {
  std::optional<double> fps;
  {
    std::lock_guard lock(g_mutex);
    if (const auto stats = g_sampler.Count(FrameRateSampler::Clock::now())) {
      g_stats = *stats;
      fps = stats->fps;
    }
  }
  if (fps) ShowTitle012(fps);
}

}  // namespace gw2

namespace {
thread_local bool t_repeat_present = false;
}  // namespace

// From window_host.cpp: called only by the D3D thread that presents the last frame again when the game has not swapped
// for 30 ms, right before that swap. Such a swap is not a game frame.
REX_EXTERN(__imp__sub_820A25D8);
REX_HOOK_RAW(sub_820A25D8) {
  t_repeat_present = true;
  __imp__sub_820A25D8(ctx, base);
}

// From window_host.cpp: each game frame. The SDK's VdSwap runs through its kernel export (compat/rex/ppc.h).
REX_HOOK_RAW(__imp__VdSwap) {
  const bool repeat = std::exchange(t_repeat_present, false);
  if (!repeat) {
    gw2::PaceGuestFrame();
    gw2::rumble::ServiceFrame(ctx, base);
    gw2::test_pad::Service([](const gw2::test_pad::Press& press) {
      rex::ui::IUISystem* ui = gw2::g_ui.load(std::memory_order_acquire);
      if (!ui) return;
      ui->PostTask([ui, press] {  // the pretend mouse, through ImGui's own input queue (never the real cursor)
        ImGuiIO& io = ui->GetImGuiIO();
        if (press.mouse == 1) io.AddMousePosEvent(press.x, press.y);
        else io.AddMouseButtonEvent(0, press.mouse == 2);
      });
    });
    gw2::FlushLogNow();
  }
  rex::compat::CallKernelExport("__imp__VdSwap", ctx, base);
  if (repeat) return;
  gw2::SyncGameDelta(base, gw2::LimiterClock::now());
  gw2::CountGuestFrame012();
  gw2::ObservePad();
}
