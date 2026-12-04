// Replay-core spike: stand-ins for the PC Plus functions the core files call that belong to features the core build
// leaves out (the launcher, menus, overlays, online services, custom and Master modes). Each does what its real one
// does when that feature is idle.

#include "frame_limiter.h"
#include "launcher_cvars.h"

namespace gw2 {
// From launcher_cvars.cpp, unchanged.
int ConfiguredFrameRate() {
  const int fps = REXCVAR_GET(gw2_frame_rate);
  return IsFrameRateChoice(fps) ? fps : kFrameRateDefault;
}
}  // namespace gw2

#include <optional>

#include <rex/ppc/context.h>

#include "crash_report.h"
#include "custom_modes.h"
#include "graphics_adapters.h"
#include "guest_memory.h"
#include "master_page.h"
#include "progression.h"

namespace gw2 {
void SetCrashInterpolationState(bool, double) {}  // crash reports are not part of the core build
GraphicsAdapterDetails EffectiveGraphicsAdapter(int) { return {}; }  // the benchmark line says "unknown graphics"
}  // namespace gw2

namespace gw2::custom_modes {
namespace {
// From custom_modes.cpp, unchanged: every mode open and counted as played on each profile, every frame, so no round
// opens with a first-play rules screen. 1.5.1 always does this, custom mode or not.
constexpr uint32_t kProfiles = 0x821F47B8;
constexpr uint32_t kProfileSize = 48;
constexpr uint32_t kProfileUsers = 4;
constexpr uint32_t kProgressOffset = 16;
constexpr uint32_t kAllModesUnlocked = 0x01 | 0x04 | 0x08 | 0x10 | 0x20;
constexpr uint32_t kModesPlayedOffset = 4;
constexpr uint32_t kUnlockIndices = 6;
void UnlockAllModes(uint8_t* base) {
  for (uint32_t user = 0; user < kProfileUsers; ++user) {
    const uint32_t mask = kProfiles + user * kProfileSize + kProgressOffset;
    const uint32_t unlocked = LoadBE32(base, mask);
    if ((unlocked & kAllModesUnlocked) != kAllModesUnlocked) StoreBE32(base, mask, unlocked | kAllModesUnlocked);
    for (uint32_t index = 0; index < kUnlockIndices; ++index) {
      const uint32_t played = mask + kModesPlayedOffset + index * 4;
      if (LoadBE32(base, played) == 0) StoreBE32(base, played, 1);
    }
  }
}
}  // namespace

// No custom mode is ever active in the core build, so each of these does what the real one does then: nothing.
void EachFrame(uint8_t* base) { UnlockAllModes(base); }
void StartRequested(PPCContext&, uint8_t*) {}
void BeforeSimTick(uint8_t*) {}
void AfterSimTick(uint8_t*) {}
void OnRoundStart(uint8_t*) {}
void OnRunEnd(const uint8_t*) {}
void ForReplay(std::optional<custom_mode::Mode>) {}
bool IsActive() { return false; }
bool LivesLimited() { return false; }
std::optional<Current> Active() { return std::nullopt; }
std::optional<Board> OwnBoard() { return std::nullopt; }
}  // namespace gw2::custom_modes

namespace gw2::master_page {
void EachFrame(PPCContext&, uint8_t*) {}  // pages the Single Player menu; never in play
bool OnMainMenu() { return false; }       // only ends a replay early once it is over
}  // namespace gw2::master_page

namespace gw2::progression {
void OnRoundStart() {}
void OnRunEnd(const run_stats::Run&, bool) {}  // Pilot progression is not kept in the core build
}  // namespace gw2::progression
