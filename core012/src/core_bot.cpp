// Replay-core spike, test only: --gw2_core_bot_mode=<mode> plays one round of that mode by itself, so a run recorded on
// ReXGlue 0.12 can be played back on 1.5.1 (the other direction of the in-step test) without anyone at the keyboard.
//
// Once the menus have shown for three seconds it starts the round the way demo.cpp starts a replay's, then steers the
// first pad with a fixed pseudo-random pattern through the game's own XInputGetState, so the recorder (demo.cpp) keeps
// the run like any other. Nothing else is sent anywhere.
#include <cmath>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "guest_memory.h"

REXCVAR_DEFINE_INT32(gw2_core_bot_mode, -1, "Test", "Play one round of this mode by itself (-1: off)");

REX_EXTERN(sub_8208FFF0);  // switches the screen (here to the in-game HUD)
REX_EXTERN(sub_82032F90);  // queues the function that sets up the next round
REX_EXTERN(sub_820334F8);  // asks for a round to start, for the pad in r3

namespace {

// As demo.cpp.
constexpr uint32_t kStartState = 0x821993F0;
constexpr uint32_t kPlaying = 2;
constexpr uint32_t kHudScreen = 0x8207CA48;
constexpr uint32_t kModeSetups[] = {0x82034EA0, 0x82034F38, 0x82034FA8, 0x82035030, 0x820350B0, 0x82035130};
constexpr int kMenuFrames = 180;

int g_menu_frames = 0;
bool g_started = false;
uint32_t g_frame = 0;
uint32_t g_seed = 0x2545F491u;
float g_move = 0, g_aim = 0;
bool g_fire = false;

uint32_t Next() {
  g_seed = g_seed * 1664525u + 1013904223u;
  return g_seed >> 8;
}

void StartRound(PPCContext& ctx, uint8_t* base, uint32_t mode) {
  PPCContext call = ctx;
  call.r3.u64 = 0;
  call.r4.u64 = 0;
  call.r5.u64 = kHudScreen;
  call.r6.u64 = 0;
  call.r7.u64 = 0;
  call.r8.u64 = 0;
  sub_8208FFF0(call, base);
  call = ctx;
  call.r3.u64 = kModeSetups[mode];
  sub_82032F90(call, base);
  call = ctx;
  call.r3.u64 = 0;
  sub_820334F8(call, base);
  REXLOG_INFO("Core bot: playing mode {}", mode);
}

}  // namespace

// XInputGetState(user, state): the first pad's state, which the bot replaces while its round plays.
REX_EXTERN(__imp__sub_82094B60);
REX_HOOK_RAW(sub_82094B60) {
  const uint32_t user = ctx.r3.u32;
  const uint32_t state = ctx.r4.u32;
  __imp__sub_82094B60(ctx, base);
  const int mode = REXCVAR_GET(gw2_core_bot_mode);
  if (mode < 0 || mode >= int(std::size(kModeSetups)) || user != 0 || state == 0) return;
  const uint32_t start = gw2::LoadBE32(base, kStartState);
  if (!g_started) {
    if (start != 0 && start != 3) return;
    if (++g_menu_frames < kMenuFrames) return;
    g_started = true;
    StartRound(ctx, base, uint32_t(mode));
    return;
  }
  if (start != kPlaying) return;
  // A new heading every half second or so, an aim that sweeps, and the trigger held in bursts.
  if (g_frame++ % 32 == 0) {
    g_move = float(Next() % 6283) / 1000.0f;
    g_fire = Next() % 4 != 0;
  }
  g_aim += 0.07f;
  const auto axis = [](float v) { return uint16_t(int16_t(std::lround(v * 30000.0f))); };
  ctx.r3.u64 = 0;  // connected
  gw2::StoreBE<uint16_t>(base, state + 4, 0);  // no buttons
  gw2::StoreBE<uint16_t>(base, state + 6, 0);  // triggers
  gw2::StoreBE<uint16_t>(base, state + 8, axis(std::cos(g_move)));
  gw2::StoreBE<uint16_t>(base, state + 10, axis(std::sin(g_move)));
  gw2::StoreBE<uint16_t>(base, state + 12, g_fire ? axis(std::cos(g_aim)) : 0);
  gw2::StoreBE<uint16_t>(base, state + 14, g_fire ? axis(std::sin(g_aim)) : 0);
}
