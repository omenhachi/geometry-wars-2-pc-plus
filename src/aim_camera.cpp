#include "aim_camera.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <bit>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/input/input.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/types.h>
#include <rex/ui/imgui_dialog.h>

#include "aspect_ratio.h"
#include "camera_view.h"
#include "cheat_menu.h"
#include "demo.h"
#include "guest_memory.h"
#include "hud_colour.h"
#include "king_records.h"
#include "launcher_cvars.h"
#include "launcher_settings.h"
#include "line_font.h"
#include "player_records.h"
#include "window_host.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

REXCVAR_DEFINE_BOOL(gw2_aim_debug, false, "Geometry Wars",
                    "Draw a dot per camera where it puts the local ship, and log the positions");
REXCVAR_DEFINE_BOOL(gw2_crosshair_motion, true, "Geometry Wars",
                    "Rotate the mouse-aim crosshair and draw its arms in when it appears and while firing");

// The SDK's XamInputGetState body, exported by rexruntime.dll. The SDK has no header for it.
namespace rex::kernel::xam {

u32 XamInputGetState_entry(u32 user_index, u32 flags, ppc_ptr_t<rex::input::X_INPUT_STATE> input_state);

}  // namespace rex::kernel::xam

namespace gw2::aim {
namespace {

using Clock = std::chrono::steady_clock;

struct CameraState {
  Mat4 view{};
  Mat4 proj{};
  bool has_view = false;
  bool has_proj = false;
  uint64_t frames = 0;  // projections captured, to tell the cameras that run every frame
};

struct State {
  std::array<CameraState, size_t(Camera::kCount)> cameras;
  float player_x = 0.0f;
  float player_y = 0.0f;
  Clock::time_point player_seen{};
  uint32_t mode = 0;  // the game mode being played, as at gw2::king::kModeAddress
};

std::mutex g_mutex;
State g_state;

// Pacifism: the ship cannot fire, so there is nothing to aim and the crosshair would only distract.
constexpr uint32_t kPacifismMode = 4;

// sub_82067A20 builds the gameplay camera; the others draw the menus and the attract mode.
constexpr Camera kGameplayCamera = Camera::kB;
// Player::Update runs every frame of a round, so a longer gap means a menu, a pause or no round.
constexpr auto kRoundTimeout = std::chrono::milliseconds(250);
// What the UI thread decided for the pad, applied by the game thread while it is fresh.
constexpr auto kOverrideTimeout = std::chrono::milliseconds(100);
// A press long enough for the game to read it at 30 FPS.
constexpr auto kPulseLength = std::chrono::milliseconds(80);

constexpr uint16_t kButtonStart = 0x0010;
constexpr uint16_t kButtonB = 0x2000;

std::atomic<int64_t> g_override_time{0};  // Clock ticks of the last decision
std::atomic<bool> g_fire{false};
std::atomic<bool> g_bomb{false};
std::atomic<int32_t> g_stick{0};  // x in the low 16 bits, y in the high
std::atomic<int64_t> g_pulse_until{0};
// Tests only (test_pad.h): both sticks held, as four 16-bit axes (left x, y, right x, y).
std::atomic<uint64_t> g_test_sticks{0};
std::atomic<bool> g_test_sticks_on{false};
std::atomic<int64_t> g_test_trigger_until{0};  // tests only: the right trigger (bomb) held until then
std::atomic<uint16_t> g_pulse_buttons{0};
std::atomic<bool> g_hide_cursor{false};  // the crosshair stands in for the cursor, or there is nothing to aim
std::atomic<int64_t> g_mouse_fired{0};  // Clock ticks of the last mouse-aimed shot

int64_t Ticks(Clock::time_point t) { return t.time_since_epoch().count(); }

Mat4 LoadMatrix(const uint8_t* base, uint32_t addr) {
  Mat4 m;
  for (size_t i = 0; i < m.size(); ++i) {
    m[i] = std::bit_cast<float>(gw2::LoadBE32(base, addr + uint32_t(i) * 4));
  }
  return m;
}

}  // namespace

void CaptureProjection(const uint8_t* base, uint32_t matrix, uint32_t lr) {
  const Camera camera = CameraForReturn(lr);
  if (camera == Camera::kCount) {
    return;
  }
  const Mat4 proj = LoadMatrix(base, matrix);
  const uint32_t mode = gw2::LoadBE32(base, gw2::king::kModeAddress);
  std::lock_guard lock(g_mutex);
  g_state.mode = mode;
  CameraState& state = g_state.cameras[size_t(camera)];
  state.proj = proj;
  state.has_proj = true;
  ++state.frames;
}

std::optional<Mat4> GameplayProjection() {
  std::lock_guard lock(g_mutex);
  const CameraState& state = g_state.cameras[size_t(kGameplayCamera)];
  if (!state.has_proj) return std::nullopt;
  return state.proj;
}

bool MouseAimedRecently() {
  const int64_t fired = g_mouse_fired.load(std::memory_order_relaxed);
  return fired != 0 &&
         Ticks(Clock::now()) - fired <= std::chrono::duration_cast<Clock::duration>(std::chrono::minutes(1)).count();
}

void ObservePlayer(float x, float y) {
  std::lock_guard lock(g_mutex);
  g_state.player_x = x;
  g_state.player_y = y;
  g_state.player_seen = Clock::now();
}

}  // namespace gw2::aim

// Player::Fire: r4 points at the aim direction, which Player::Update eases towards the right stick, and the bullets
// leave at its atan2. With the mouse the shots go straight at the cursor instead of sweeping round to it. The game's
// own direction is overwritten, so it eases on from there once the button is let go.
REX_EXTERN(__imp__sub_8204EFD0);
REX_HOOK_RAW(sub_8204EFD0) {
  using namespace gw2::aim;
  const uint32_t player = ctx.r3.u32;
  const uint32_t direction = ctx.r4.u32;
  const int64_t now = Ticks(Clock::now());
  if (direction != 0 && g_fire.load(std::memory_order_relaxed) &&
      now - g_override_time.load(std::memory_order_relaxed) <=
          std::chrono::duration_cast<Clock::duration>(kOverrideTimeout).count() &&
      gw2::players::IsPlayer(base, player) && gw2::LoadBE32(base, player + gw2::cheats::kPlayerIndexOffset) == 0) {
    // The stick is the arena direction with y flipped (AimStick).
    const int32_t stick = g_stick.load(std::memory_order_relaxed);
    const float x = float(int16_t(stick & 0xFFFF)) / 32767.0f;
    const float y = -float(int16_t(uint32_t(stick) >> 16)) / 32767.0f;
    gw2::StoreBE32(base, direction, std::bit_cast<uint32_t>(x));
    gw2::StoreBE32(base, direction + 4, std::bit_cast<uint32_t>(y));
  }
  gw2::demo::OnFire(base, player, direction);
  __imp__sub_8204EFD0(ctx, base);
}

// Builds a view matrix (r3) by inverting the camera's world matrix (r4).
REX_EXTERN(__imp__sub_8206A1C8);
REX_HOOK_RAW(sub_8206A1C8) {
  const uint32_t out = ctx.r3.u32;
  const uint32_t world = ctx.r4.u32;
  const gw2::aim::Camera camera = gw2::aim::CameraForReturn(uint32_t(ctx.lr));
  __imp__sub_8206A1C8(ctx, base);
  if (camera == gw2::aim::Camera::kCount) {
    return;
  }
  if (camera == gw2::aim::kGameplayCamera) {
    gw2::camera_view::OnGameplayView(base, out, gw2::aim::LoadMatrix(base, world));
  }
  const gw2::aim::Mat4 view = gw2::aim::LoadMatrix(base, out);
  std::lock_guard lock(gw2::aim::g_mutex);
  gw2::aim::CameraState& state = gw2::aim::g_state.cameras[size_t(camera)];
  state.view = view;
  state.has_view = true;
}

// Named like the SDK's export, so REX_EXTERN would call this hook again: the original is called by its entry point.
// The mouse replaces the right stick while the left button is held instead of adding to it.
REX_HOOK_RAW(__imp__XamInputGetState) {
  const uint32_t user_index = ctx.r3.u32;
  const uint32_t state_ptr = ctx.r5.u32;
  rex::ppc::HostToGuestFunction<rex::kernel::xam::XamInputGetState_entry>(ctx, base);
  if (ctx.r3.u32 != 0 || state_ptr == 0 || (user_index != 0 && (user_index & 0xFF) != 0xFF)) {
    return;
  }
  using namespace gw2::aim;
  const int64_t now = Ticks(Clock::now());
  // The gamepad follows the 4-byte packet number: buttons, triggers, then the four stick axes.
  const uint32_t pad = state_ptr + 4;
  // The Konami code, and look mode's controller (the right stick turns the view, RT fires, LT bombs).
  gw2::camera_view::BeforeTurn(base, pad);
  // Chase facing another way: the sticks turn with it. The mouse below aims on the arena itself, so it isn't turned.
  gw2::camera_view::TurnSticks(base, pad);
  gw2::camera_view::AfterTurn(base, pad);
  if (now < g_pulse_until.load(std::memory_order_relaxed)) {
    const uint16_t buttons = gw2::LoadBE16(base, pad) | g_pulse_buttons.load(std::memory_order_relaxed);
    gw2::StoreBE<uint16_t>(base, pad, buttons);
  }
  if (now < g_test_trigger_until.load(std::memory_order_relaxed)) base[pad + 3] = 255;  // right trigger
  if (g_test_sticks_on.load(std::memory_order_relaxed)) {
    const uint64_t sticks = g_test_sticks.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < 4; ++i) gw2::StoreBE<int16_t>(base, pad + 4 + i * 2, int16_t(sticks >> (16 * i)));
  }
  if (now - g_override_time.load(std::memory_order_relaxed) >
      std::chrono::duration_cast<Clock::duration>(kOverrideTimeout).count()) {
    return;
  }
  if (g_bomb.load(std::memory_order_relaxed)) {
    base[pad + 3] = 255;  // right trigger
  }
  if (g_fire.load(std::memory_order_relaxed)) {
    const int32_t stick = g_stick.load(std::memory_order_relaxed);
    gw2::StoreBE<int16_t>(base, pad + 8, int16_t(stick & 0xFFFF));
    gw2::StoreBE<int16_t>(base, pad + 10, int16_t(uint32_t(stick) >> 16));
  }
}

namespace gw2::aim {
void HoldTestSticks(int16_t lx, int16_t ly, int16_t rx, int16_t ry) {
  g_test_sticks.store(uint64_t(uint16_t(lx)) | uint64_t(uint16_t(ly)) << 16 | uint64_t(uint16_t(rx)) << 32 |
                          uint64_t(uint16_t(ry)) << 48,
                      std::memory_order_relaxed);
  g_test_sticks_on.store(true, std::memory_order_relaxed);
}

void PulseTestTrigger() {
  g_test_trigger_until.store(Ticks(Clock::now() + kPulseLength), std::memory_order_relaxed);
}

void PulseButtons(uint16_t buttons) {
  g_pulse_buttons.store(buttons, std::memory_order_relaxed);
  g_pulse_until.store(Ticks(Clock::now() + kPulseLength), std::memory_order_relaxed);
}
}  // namespace gw2::aim

namespace gw2 {
namespace {

using aim::Clock;

constexpr ImU32 kCameraColors[] = {IM_COL32(255, 60, 60, 255), IM_COL32(60, 255, 90, 255),
                                   IM_COL32(70, 160, 255, 255)};
constexpr const char* kCameraNames[] = {"A", "B", "C"};
// The game is a wall of neon, so the crosshair has to outshine it: arms as thick as the player's bullets, shifting
// through the spectrum, with a glow and a dark outline that keeps it readable on explosions.
constexpr ImU32 kCrosshairOutline = IM_COL32(0, 0, 0, 200);
// As shares of the canvas height: arms about as thick as a bullet, and the size of the whole crosshair.
constexpr float kCrosshairThicknessShare = 0.008f;
constexpr float kCrosshairSizeShare = 0.075f;
constexpr int kCrosshairSegments = 6;  // per arm, for the colour gradient
constexpr float kCrosshairTurnsPerSecond = 0.15f;
constexpr float kCrosshairHueCyclesPerSecond = 0.5f;
// How fast the arms ease towards their target spread, per second.
constexpr float kCrosshairEase = 14.0f;
// The crosshair stays this long after the mouse last moved, then the arrows or a controller have the aim.
constexpr auto kCrosshairLinger = std::chrono::seconds(3);
// Look mode's crosshair: this far ahead of the ship on the arena floor.
constexpr float kLookCrossDistance = 140.0f;
// Look mode's edge arrows: at most this many, the nearest.
constexpr size_t kEdgeArrows = 12;
// As a share of the canvas height: about one ship radius at 720 lines.
constexpr float kDeadZoneShare = 0.025f;

// A fully saturated colour at hue h (wrapped to 0..1), mixed towards white by `white`.
ImU32 Neon(float h, float white, float alpha) {
  float r, g, b;
  ImGui::ColorConvertHSVtoRGB(h - std::floor(h), 1.0f, 1.0f, r, g, b);
  return ImGui::ColorConvertFloat4ToU32(
      ImVec4(r + (1.0f - r) * white, g + (1.0f - g) * white, b + (1.0f - b) * white, alpha));
}

// How the crosshair's colours spread: the full spectrum (a quarter of it per arm), or with an interface colour chosen
// (hud_colour.h), every arm in that colour with a slight shimmer along it, paler as the colour is.
struct CrosshairPalette {
  float arm_step = 0.25f;
  float segment_step = 0.04f;
  float centre_offset = 0.5f;
  float white = 0.0f;
};

const CrosshairPalette kSpectrum{};

// One pass of the four arms pointing at p, turned by angle. Each runs from `outer` in to `inner` from the centre; a
// negative inner carries the arms past the centre, so they cross. Each arm is a gradient from hue, spread by the
// palette.
void DrawCrosshairArms(ImDrawList* draw, ImVec2 p, float angle, float inner, float outer, float hue, float white,
                       float alpha, float thickness, bool outline, const CrosshairPalette& palette, int arms = 4) {
  for (int i = 0; i < arms; ++i) {
    const float a = angle + float(i) * 6.2831855f / float(arms);
    const float c = std::cos(a);
    const float s = std::sin(a);
    for (int k = 0; k < kCrosshairSegments; ++k) {
      const float r0 = outer + (inner - outer) * float(k) / kCrosshairSegments;
      const float r1 = outer + (inner - outer) * float(k + 1) / kCrosshairSegments;
      const ImU32 color =
          outline ? kCrosshairOutline
                  : Neon(hue + float(i) * palette.arm_step + float(k) * palette.segment_step,
                         white + (1.0f - white) * palette.white, alpha);
      draw->AddLine(ImVec2(p.x + c * r0, p.y + s * r0), ImVec2(p.x + c * r1, p.y + s * r1), color, thickness);
    }
  }
}

// The crosshair styles: the classic four arms, or a pilot reward (progression_rules.h) worn as gw2_crosshair.
enum class Style { kClassic, kDiamond, kReticle, kStarburst, kHalo };

Style CurrentStyle() {
  const std::string name = REXCVAR_GET(gw2_crosshair);
  if (name == "diamond") return Style::kDiamond;
  if (name == "reticle") return Style::kReticle;
  if (name == "starburst") return Style::kStarburst;
  if (name == "halo") return Style::kHalo;
  return Style::kClassic;
}

// A neon ring in the same four passes as the arms, its colour turning with the hue; `gaps` breaks it into that many
// arcs (0: whole), `sides` makes it a polygon.
void DrawRing(ImDrawList* draw, ImVec2 p, float r, float angle, float hue, float thickness, const CrosshairPalette& palette,
              int gaps = 0, int sides = 48) {
  struct Pass {
    float white, alpha, width;
    bool outline;
  };
  const Pass passes[] = {{0.0f, 1.0f, thickness + 4.0f, true}, {0.0f, 0.35f, thickness * 3.0f, false},
                         {0.1f, 1.0f, thickness, false}, {0.75f, 1.0f, thickness * 0.4f, false}};
  for (const Pass& pass : passes) {
    for (int i = 0; i < sides; ++i) {
      if (gaps > 0 && i % (sides / gaps) < 2) continue;  // each arc's first two segments are its gap
      const float a0 = angle + 6.2831855f * float(i) / float(sides);
      const float a1 = angle + 6.2831855f * float(i + 1) / float(sides);
      const ImU32 colour = pass.outline ? kCrosshairOutline
                                        : Neon(hue + palette.arm_step * float(i) / float(sides) * 4.0f,
                                               pass.white + (1.0f - pass.white) * palette.white, pass.alpha);
      draw->AddLine(ImVec2(p.x + std::cos(a0) * r, p.y + std::sin(a0) * r),
                    ImVec2(p.x + std::cos(a1) * r, p.y + std::sin(a1) * r), colour, pass.width);
    }
  }
}

void DrawCrosshair(ImDrawList* draw, ImVec2 p, float size, float thickness, float angle, float spread, float hue,
                   const CrosshairPalette& palette, Style style = Style::kClassic) {
  // spread 1 is the resting gap, 0 the arms just meeting, below 0 crossing.
  float inner = size * 0.3f * spread;
  float outer = inner + size * 0.7f;
  int arms = 4;
  float arm_angle = angle;
  switch (style) {
    case Style::kClassic:
      break;
    case Style::kDiamond:  // a diamond round arms set between its corners
      DrawRing(draw, p, size * 0.62f * std::max(spread, 0.4f), angle, hue, thickness * 0.7f, palette, 0, 4);
      arm_angle = angle + 0.7853982f;
      outer = inner + size * 0.45f;
      break;
    case Style::kReticle:  // a ring, short ticks through it
      DrawRing(draw, p, size * 0.55f, angle * 0.5f, hue, thickness * 0.6f, palette);
      inner = size * (0.35f + 0.1f * spread);
      outer = size * 0.8f;
      break;
    case Style::kStarburst:  // eight thinner arms
      arms = 8;
      thickness *= 0.7f;
      outer = inner + size * 0.6f;
      break;
    case Style::kHalo:  // a broken ring round the classic arms
      DrawRing(draw, p, size * 0.85f, -angle, hue + 0.5f, thickness * 0.55f, palette, 4);
      break;
  }
  DrawCrosshairArms(draw, p, arm_angle, inner, outer, hue, 0.0f, 1.0f, thickness + 4.0f, true, palette, arms);
  DrawCrosshairArms(draw, p, arm_angle, inner, outer, hue, 0.0f, 0.35f, thickness * 3.0f, false, palette, arms);
  DrawCrosshairArms(draw, p, arm_angle, inner, outer, hue, 0.1f, 1.0f, thickness, false, palette, arms);
  DrawCrosshairArms(draw, p, arm_angle, inner, outer, hue, 0.75f, 1.0f, thickness * 0.4f, false, palette, arms);
  draw->AddCircleFilled(p, thickness * 0.9f + 2.0f, kCrosshairOutline);
  draw->AddCircleFilled(p, thickness * 0.9f, Neon(hue + palette.centre_offset, 0.6f, 1.0f));
}

// The crosshair in the interface colour: Green and Rainbow keep the spectrum, anything else tints it.
float TintCrosshair(float hue, CrosshairPalette& palette) {
  using gw2::hud_colour::Preset;
  const Preset preset = gw2::hud_colour::CurrentPreset();
  if (preset == Preset::kGreen || preset == Preset::kRainbow) return hue;
  // The moving palettes move it too.
  const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  const auto look = gw2::hud_colour::CurrentLook(now);
  if (!look) return hue;
  palette = {0.0f, 0.008f, 0.0f, 1.0f - std::clamp(look->saturation, 0.0f, 1.0f)};
  // The moving hue becomes a gentle shimmer around the chosen one.
  return look->hue / 360.0f + 0.03f * std::sin(hue * 6.2831855f);
}

class MouseAimOverlay final : public rex::ui::ImGuiDialog {
 public:
  explicit MouseAimOverlay(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    aim::State state;
    {
      std::lock_guard lock(aim::g_mutex);
      state = aim::g_state;
    }
    const auto now = Clock::now();
    const bool in_round = now - state.player_seen <= aim::kRoundTimeout;
    const bool ui_blocked = io.WantCaptureMouse || io.WantCaptureKeyboard || CheatMenuOpen() || !GameInputActive();
    const bool usable = !ui_blocked && WindowFocused();

    if (usable && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      aim::g_pulse_buttons.store(in_round ? aim::kButtonStart : aim::kButtonB, std::memory_order_relaxed);
      aim::g_pulse_until.store(aim::Ticks(now + aim::kPulseLength), std::memory_order_relaxed);
    }

    const double canvas_aspect = CanvasAspect(ParseAspectRatio(REXCVAR_GET(gw2_aspect_ratio)));
    const aim::Rect canvas = aim::FitCanvas(io.DisplaySize.x, io.DisplaySize.y, canvas_aspect);
    DrawSecretBanner(canvas);
    if (REXCVAR_GET(gw2_aim_debug) && in_round) {
      DrawDebug(state, canvas);
    }

    const bool keyboard = rex::cvar::GetFlagByName(kKeyboardKey) == "true";
    const bool mouse_valid = ImGui::IsMousePosValid();
    if (mouse_valid && (io.MousePos.x != last_mouse_.x || io.MousePos.y != last_mouse_.y)) {
      last_mouse_ = io.MousePos;
      mouse_moved_ = now;
    }
    const bool fire = io.MouseDown[0];
    const bool bomb = io.MouseDown[1];
    const aim::CameraState& camera = state.cameras[size_t(aim::kGameplayCamera)];
    const bool pacifism = state.mode == aim::kPacifismMode;
    // A replay aims for itself: no crosshair following the viewer's mouse.
    const bool active = keyboard && in_round && usable && mouse_valid && !pacifism && !demo::Watching() &&
                        camera.has_view && camera.has_proj;
    // Look mode: the mouse turns the view (the cursor held in the window's middle) and shots go straight ahead.
    const bool look = keyboard && in_round && usable && !demo::Watching() && camera_view::LookActive();
    HoldCursorForLook(look && camera_view::LookHoldsMouse());

    if (look && fire && !pacifism) {
      const float yaw = camera_view::LookYaw();
      stick_ = {int16_t(std::lround(std::cos(yaw) * 32767.0f)), int16_t(std::lround(-std::sin(yaw) * 32767.0f))};
    } else if (active && fire) {
      const auto target = aim::UnprojectToArenaBelowHorizon(camera.view, camera.proj,
                                                            aim::WindowToNdc({io.MousePos.x, io.MousePos.y}, canvas));
      const auto ship_ndc = aim::ProjectToNdc(camera.view, camera.proj, state.player_x, state.player_y, 0.0f);
      if (target && ship_ndc) {
        // The dead zone is measured on screen, where the player sees the cursor resting on the ship.
        const aim::Vec2 ship_px = aim::NdcToWindow(*ship_ndc, canvas);
        const float dx = io.MousePos.x - ship_px.x;
        const float dy = io.MousePos.y - ship_px.y;
        if (dx * dx + dy * dy > (kDeadZoneShare * canvas.height) * (kDeadZoneShare * canvas.height)) {
          stick_ = aim::AimStick({state.player_x, state.player_y}, *target, 0.0f, stick_);
        }
      }
    }
    aim::g_stick.store(int32_t(uint16_t(stick_.x)) | (int32_t(uint16_t(stick_.y)) << 16), std::memory_order_relaxed);
    const bool shooting = (active || (look && !pacifism)) && fire;
    aim::g_fire.store(shooting && (stick_.x != 0 || stick_.y != 0), std::memory_order_relaxed);
    if (shooting) {
      aim::g_mouse_fired.store(aim::Ticks(now), std::memory_order_relaxed);
    }
    aim::g_bomb.store((active || look) && bomb, std::memory_order_relaxed);
    aim::g_override_time.store(aim::Ticks(now), std::memory_order_relaxed);

    // The arrows only draw, so they show whenever look mode does, focused or not.
    if (in_round && !demo::Watching() && camera_view::LookActive()) DrawEdgeArrows(state, canvas);
    // Look mode: the crosshair sits ahead of the ship, where the shots go.
    ImVec2 cross = io.MousePos;
    bool look_cross = false;
    if (look && !pacifism && camera.has_view && camera.has_proj) {
      const float yaw = camera_view::LookYaw();
      const auto ahead = aim::ProjectToNdc(camera.view, camera.proj, state.player_x + std::cos(yaw) * kLookCrossDistance,
                                           state.player_y + std::sin(yaw) * kLookCrossDistance, 0.0f);
      if (ahead) {
        const aim::Vec2 p = aim::NdcToWindow(*ahead, canvas);
        cross = ImVec2(p.x, p.y);
        look_cross = true;
      }
    }
    const bool crosshair = look_cross || (active && !look && (fire || now - mouse_moved_ <= kCrosshairLinger));
    aim::g_hide_cursor.store(crosshair || look || (keyboard && in_round && usable && pacifism), std::memory_order_relaxed);
    if (!crosshair) {
      spread_ = kAppearSpread;  // the arms fly in again next time it shows
      return;
    }
    const float dt = std::clamp(io.DeltaTime, 0.0f, 0.1f);
    const float target = fire ? kFiringSpread : 1.0f;
    float angle = 0.785398f;  // still: an X
    float hue = 0.5f;         // still: cyan, the game's own grid colour shifted brighter
    if (REXCVAR_GET(gw2_crosshair_motion)) {
      angle_ = std::fmod(angle_ + dt * kCrosshairTurnsPerSecond * 6.2831855f, 6.2831855f);
      hue_ = std::fmod(hue_ + dt * kCrosshairHueCyclesPerSecond, 1.0f);
      angle = angle_;
      hue = hue_;
      spread_ += (target - spread_) * std::min(1.0f, dt * kCrosshairEase);
    } else {
      spread_ = 1.0f;
    }
    CrosshairPalette palette = kSpectrum;
    hue = TintCrosshair(hue, palette);
    DrawCrosshair(ImGui::GetForegroundDrawList(), cross, canvas.height * kCrosshairSizeShare,
                  std::max(3.0f, canvas.height * kCrosshairThicknessShare), angle, spread_, hue, palette,
                  CurrentStyle());
  }

 private:
  // The Konami code's banner: which view it chose, big and loud in the middle of the screen for a moment.
  void DrawSecretBanner(const aim::Rect& canvas) {
    const int64_t ago = camera_view::SecretChangedMs();
    if (ago < 0 || ago > 2600) return;
    const uint8_t view = camera_view::SecretViewNow();
    const char* title = view == 1 ? "Chase cam" : view == 2 ? "First person" : "Classic view";
    const char* note = view == 0 ? "" : "Turn with the right stick or the mouse";
    const float t = float(ago) / 1000.0f;
    const float alpha = std::clamp(std::min(t / 0.15f, (2.6f - t) / 0.5f), 0.0f, 1.0f);
    const float pop = 1.0f + 0.25f * std::max(0.0f, 1.0f - t / 0.25f);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float size = canvas.height * 0.085f * pop;
    const float w = line_font::GameWidth(title, size);
    const ImVec2 at(canvas.x + (canvas.width - w) * 0.5f, canvas.y + canvas.height * 0.36f);
    const float hue = std::fmod(float(t) * 0.6f, 1.0f);
    for (int glow = 3; glow >= 1; --glow) {
      line_font::GameText(draw, at, size, title, Neon(hue, 0.0f, 0.18f * alpha), size * 0.06f * float(glow) * 2.0f);
    }
    line_font::GameText(draw, at, size, title, Neon(hue, 0.55f, alpha), std::max(2.0f, size * 0.06f));
    if (*note) {
      const float ns = canvas.height * 0.03f;
      line_font::GameText(draw, ImVec2(canvas.x + (canvas.width - line_font::GameWidth(note, ns)) * 0.5f, at.y + size * 1.5f),
                          ns, note, Neon(0.0f, 0.85f, 0.9f * alpha), std::max(1.0f, ns * 0.07f));
    }
  }

  // Look mode's edge arrows: each enemy off the screen gets an arrow at the screen's edge, pointing its way from the
  // ship, bigger and brighter the closer it is. The nearest dozen, so a swarm reads as a direction, not a wall.
  void DrawEdgeArrows(const aim::State& state, const aim::Rect& canvas) {
    const aim::CameraState& camera = state.cameras[size_t(aim::kGameplayCamera)];
    if (!camera.has_view || !camera.has_proj) return;
    const float yaw = camera_view::LookYaw();
    const float fx = std::cos(yaw), fy = std::sin(yaw);  // ahead on the arena; screen right is (-fy, fx)
    struct Arrow {
      float distance, angle;
    };
    std::vector<Arrow> arrows;
    for (const camera_view::Blip& b : camera_view::Enemies()) {
      const auto ndc = aim::ProjectToNdc(camera.view, camera.proj, b.x, b.y, 0.0f);
      if (ndc && std::fabs(ndc->x) < 0.97f && std::fabs(ndc->y) < 0.97f) continue;  // on screen
      const float rx = b.x - state.player_x, ry = b.y - state.player_y;
      const float side = rx * -fy + ry * fx, ahead = rx * fx + ry * fy;
      arrows.push_back({std::hypot(rx, ry), std::atan2(-ahead, side)});  // window angle, y down
    }
    std::sort(arrows.begin(), arrows.end(), [](const Arrow& a, const Arrow& b) { return a.distance < b.distance; });
    if (arrows.size() > kEdgeArrows) arrows.resize(kEdgeArrows);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const ImVec2 centre(canvas.x + canvas.width * 0.5f, canvas.y + canvas.height * 0.5f);
    const float rx = canvas.width * 0.46f, ry = canvas.height * 0.43f;
    const double now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    for (const Arrow& a : arrows) {
      const float closeness = std::clamp(1.0f - a.distance / 700.0f, 0.15f, 1.0f);
      const float size = canvas.height * (0.014f + 0.018f * closeness);
      const float c = std::cos(a.angle), s = std::sin(a.angle);
      const ImVec2 tip(centre.x + c * rx, centre.y + s * ry);
      // Long and narrow, so the point is plain: 2.6 sizes long, 1.4 wide at the back.
      const ImVec2 back(tip.x - c * size * 2.6f, tip.y - s * size * 2.6f);
      const float half = size * 0.7f;
      const ImVec2 l(back.x - s * half, back.y + c * half), r(back.x + s * half, back.y - c * half);
      const float pulse = 0.75f + 0.25f * float(std::sin(now * 8.0 + a.distance * 0.02));
      // Hot red near, orange further off; a soft glow behind and a white-hot edge.
      const float hue = 0.0f + 0.07f * (1.0f - closeness);
      const ImU32 glow = Neon(hue, 0.0f, 0.45f * closeness * pulse);
      const ImU32 fill = Neon(hue, 0.0f, (0.6f + 0.4f * closeness) * pulse);
      const float g = size * 0.45f;
      draw->AddTriangleFilled(ImVec2(tip.x + c * g, tip.y + s * g), ImVec2(l.x - c * g - s * g, l.y - s * g + c * g),
                              ImVec2(r.x - c * g + s * g, r.y - s * g - c * g), glow);
      draw->AddTriangleFilled(tip, l, r, fill);
      draw->AddTriangle(tip, l, r, Neon(hue, 0.7f, 0.9f * pulse), std::max(1.5f, size * 0.12f));
    }
  }

  // Look mode: each frame the cursor's move from the window's middle turns the view, and the cursor goes back to the
  // middle, so it never reaches an edge. Only while the game window has focus and a round is on; the first frame only
  // places it.
  void HoldCursorForLook(bool look) {
#if defined(_WIN32)
    const HWND window = static_cast<HWND>(NativeWindowHandle());
    if (!look || window == nullptr) {
      look_held_ = false;
      return;
    }
    RECT client{};
    if (!GetClientRect(window, &client)) return;
    POINT middle{(client.right - client.left) / 2, (client.bottom - client.top) / 2};
    ClientToScreen(window, &middle);
    POINT at{};
    GetCursorPos(&at);
    if (look_held_) camera_view::AddLook(float(at.x - middle.x) * camera_view::LookPerPixel());
    SetCursorPos(middle.x, middle.y);
    look_held_ = true;
#else
    (void)look;
#endif
  }

  void DrawDebug(const aim::State& state, const aim::Rect& canvas) {
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float size = ImGui::GetFontSize();
    const bool log = ++debug_frames_ % 120 == 0;
    for (size_t i = 0; i < state.cameras.size(); ++i) {
      const aim::CameraState& camera = state.cameras[i];
      if (!camera.has_view || !camera.has_proj) {
        continue;
      }
      const auto ndc = aim::ProjectToNdc(camera.view, camera.proj, state.player_x, state.player_y, 0.0f);
      if (log) {
        REXLOG_INFO("Aim debug: camera {} frames={} player=({:.2f}, {:.2f}) behind={} ndc=({:.3f}, {:.3f})",
                    kCameraNames[i], camera.frames, state.player_x, state.player_y, !ndc, ndc ? ndc->x : 0.0f,
                    ndc ? ndc->y : 0.0f);
      }
      if (!ndc) {
        continue;
      }
      const aim::Vec2 p = aim::NdcToWindow(*ndc, canvas);
      draw->AddCircleFilled(ImVec2(p.x, p.y), size * 0.35f, kCameraColors[i]);
      draw->AddText(ImVec2(p.x + size * 0.5f, p.y - size * 0.5f), kCameraColors[i], kCameraNames[i]);
    }
    if (log) {
      REXLOG_INFO("Aim debug: stick=({}, {}) fire={} bomb={}", stick_.x, stick_.y,
                  aim::g_fire.load(std::memory_order_relaxed), aim::g_bomb.load(std::memory_order_relaxed));
    }
  }

  // Where the arms start when the crosshair appears, and where they sit while firing: crossed at the centre.
  static constexpr float kAppearSpread = 3.0f;
  static constexpr float kFiringSpread = -0.35f;

  float spread_ = kAppearSpread;
  float angle_ = 0.0f;
  float hue_ = 0.0f;
  ImVec2 last_mouse_{-1.0f, -1.0f};
  Clock::time_point mouse_moved_{};
  aim::Stick stick_{0, 0};
  bool look_held_ = false;  // look mode has the cursor in the window's middle
  uint64_t debug_frames_ = 0;
};

}  // namespace

void CreateMouseAim(rex::ui::ImGuiDrawer* drawer) {
  new MouseAimOverlay(drawer);  // retained by the drawer for the session
}

bool aim::InRound() {
  std::lock_guard lock(aim::g_mutex);
  return Clock::now() - aim::g_state.player_seen <= aim::kRoundTimeout;
}

bool AimHidesCursor() {
  return aim::g_hide_cursor.load(std::memory_order_relaxed);
}

}  // namespace gw2
