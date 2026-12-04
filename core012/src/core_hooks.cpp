// Replay-core spike: the parts of PC Plus hooks whose full files bring in the launcher, overlays or online services.
// Each keeps exactly what those hooks do while a replay plays offline, copied from 1.5.1 (the file named on each).
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>

#include "cheat_rules.h"
#include "demo.h"
#include "frame_limiter.h"
#include "guest_memory.h"
#include "player_records.h"
#include "run_stats_hooks.h"

// From aim_camera.cpp. Player::Fire: r4 points at the aim direction. The mouse override there applies only while the
// mouse aims (never in a replay), so what remains is the replay's own shot direction (demo.cpp).
REX_EXTERN(__imp__sub_8204EFD0);
REX_HOOK_RAW(sub_8204EFD0) {
  const uint32_t player = ctx.r3.u32;
  const uint32_t direction = ctx.r4.u32;
  gw2::demo::OnFire(base, player, direction);
  __imp__sub_8204EFD0(ctx, base);
}

// From live_fix.cpp. XSessionWriteStats: the score of a finished game. Offline, and in a replay, nothing is kept or
// sent; only the run's end and the replay are told.
REX_EXTERN(__imp__sub_820E88F8);
REX_HOOK_RAW(sub_820E88F8) {
  __imp__sub_820E88F8(ctx, base);
  gw2::run::OnScoreWritten(base);
  gw2::demo::OnScoreWritten();
}

// From player_rumble_hooks.cpp, without the rumble. Player::Kill: a death, and the run's end on its last life.
REX_EXTERN(__imp__sub_8204E988);
REX_HOOK_RAW(sub_8204E988) {
  const uint32_t player = ctx.r3.u32;
  const uint32_t index = gw2::players::IsPlayer(base, player)
                             ? gw2::LoadBE32(base, player + gw2::cheats::kPlayerIndexOffset)
                             : gw2::players::kRecordCount;
  if (index >= gw2::players::kRecordCount) {
    __imp__sub_8204E988(ctx, base);
    return;
  }
  const bool final_life = gw2::LoadBE32(base, gw2::players::LivesAddress(index)) == 0;
  __imp__sub_8204E988(ctx, base);
  gw2::run::OnDeath(base, player, final_life);
}

// From player_rumble_hooks.cpp, without the rumble and custom modes. The score award for a kill.
REX_EXTERN(__imp__sub_820408D0);
REX_HOOK_RAW(sub_820408D0) {
  const uint32_t event = ctx.r3.u32;
  const uint32_t player = event != 0 ? gw2::LoadBE32(base, event + 4) : 0;
  const uint32_t index = gw2::players::IsPlayer(base, player)
                             ? gw2::LoadBE32(base, player + gw2::cheats::kPlayerIndexOffset)
                             : gw2::players::kRecordCount;
  if (index >= gw2::players::kRecordCount) {
    __imp__sub_820408D0(ctx, base);
    return;
  }
  const uint32_t score = gw2::players::kFirstRecordAddress + index * gw2::players::kRecordStride + 40;
  const int64_t score_before = int64_t(gw2::LoadBE64(base, score));
  const uint32_t enemy = ctx.r4.u32;
  __imp__sub_820408D0(ctx, base);
  gw2::run::OnKill(base, event, enemy, player, int64_t(gw2::LoadBE64(base, score)) - score_before);
}

// From deadline_rank_hooks.cpp, without Deadline's rank readout. The in-game HUD: the run's clock, and its timer end.
REX_EXTERN(__imp__sub_8207CA48);
REX_HOOK_RAW(sub_8207CA48) {
  __imp__sub_8207CA48(ctx, base);
  gw2::run::OnHud(base);
}

// From launcher_cvars.cpp, with the same defaults, except online: the core build has no online code, so it is off.
REXCVAR_DEFINE_BOOL(show_launcher, true, "Launcher", "");
REXCVAR_DEFINE_BOOL(gw2_skip_launcher, false, "Launcher", "");
REXCVAR_DEFINE_INT32(gw2_frame_rate, gw2::kFrameRateDefault, "Geometry Wars", "");
REXCVAR_DEFINE_BOOL(gw2_online_leaderboards, false, "Geometry Wars", "");
REXCVAR_DEFINE_BOOL(gw2_share_replays, false, "Geometry Wars", "");
REXCVAR_DEFINE_STRING(gw2_player_name, "", "Geometry Wars", "");
REXCVAR_DEFINE_BOOL(gw2_player_name_asked, false, "Geometry Wars", "");
