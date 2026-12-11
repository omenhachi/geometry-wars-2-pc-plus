// Ironman (ironman.h): the six modes as one game.

#include "ironman.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include <rex/hook.h>
#include <rex/logging.h>

#include "guest_memory.h"
#include "ironman_rules.h"
#include "player_records.h"

REX_EXTERN(sub_82032F90);  // queues the function that sets up the next round
REX_EXTERN(sub_820334F8);  // asks for a round to start, for the pad in r3

namespace gw2::ironman {
namespace {

constexpr uint32_t kStartState = 0x821993F0;  // 0 or 3 in the menus, 1 as a round begins, 2 in play, 4 at Game Over
constexpr uint32_t kSetupAddress = 0x821993CC;  // the round setup function sub_82032F90 queues
constexpr uint32_t kPlayingPad = 0x821993E0 + 12;
constexpr uint32_t kModeAddress = 0x8219D254;
constexpr uint32_t kElapsedAddress = 0x8219CE68;  // the round's game seconds (float)
// Each mode's round setup, by mode id (custom_modes.cpp has the same).
constexpr uint32_t kModeSetups[] = {0x82034EA0, 0x82034F38, 0x82034FA8, 0x82035030, 0x820350B0, 0x82035130};
// In a player's record: the score, and the scores of its next extra bomb and next extra ship (sub_820408D0).
constexpr uint32_t kScoreOffset = 40;
constexpr uint32_t kBombThresholdOffset = 72;
constexpr uint32_t kShipThresholdOffset = 80;
constexpr uint32_t kTimeUp = 2;
// The settings' bombs for each ship (custom_modes.cpp): the bomb input reads it as "this mode has bombs" (or a flag at
// +15868, bit 2). King, Pacifism and Waves set neither.
constexpr uint32_t kSettingsBombs = 0x82199470 + 15864;  // sub_82034408's reason for a timer run out or a last ship lost

struct State {
  size_t leg = 0;
  bool ending = false;     // the mode's end was asked for in this tick: the next starts after it
  bool switching = false;  // the next mode's round is being set up
  bool quit = false;
  uint64_t score = 0;
  uint32_t multiplier = 1;
  uint32_t bombs = 0;
  float earlier = 0;  // game seconds in the modes before this one
};

std::mutex g_mutex;
State g_state;
std::atomic<bool> g_on{false};
std::atomic<bool> g_switching{false};

float LoadF(const uint8_t* base, uint32_t at) {
  const uint32_t bits = LoadBE32(base, at);
  float value;
  std::memcpy(&value, &bits, 4);
  return value;
}

const char* ModeName(uint32_t mode) {
  constexpr const char* kNames[] = {"Deadline", "Evolved", "Sequence", "Waves", "Pacifism", "King"};
  return mode < std::size(kNames) ? kNames[mode] : "?";
}

}  // namespace

void SetOn(bool on) {
  std::lock_guard lock(g_mutex);
  g_state = State{};
  g_on.store(on, std::memory_order_relaxed);
  g_switching.store(false, std::memory_order_relaxed);
}

bool On() {
  return g_on.load(std::memory_order_relaxed);
}

size_t Leg() {
  std::lock_guard lock(g_mutex);
  return g_state.leg;
}

float EarlierTime() {
  std::lock_guard lock(g_mutex);
  return g_state.earlier;
}

bool HoldRoundEnd(uint8_t* base, uint32_t reason) {
  if (!On() || reason != kTimeUp) return false;
  std::lock_guard lock(g_mutex);
  if (g_state.ending) return true;  // asked again in the same tick
  if (g_state.leg >= kLastLeg) return false;
  if (const uint32_t mode = LoadBE32(base, kModeAddress); mode != kLegs[g_state.leg]) {
    // Never seen: the game is playing a mode the run isn't in. Let it end as it asks, and count the run as nothing.
    if (!g_state.quit) {
      REXLOG_WARN("Ironman: {} ended, but the run is in {} (mode {} of 6); the run doesn't count", ModeName(mode),
                  ModeName(kLegs[g_state.leg]), g_state.leg + 1);
    }
    g_state.quit = true;
    return false;
  }
  g_state.ending = true;
  return true;
}

void OnRoundEnd(uint32_t reason) {
  if (!On() || reason == kTimeUp) return;
  std::lock_guard lock(g_mutex);
  if (!g_state.quit) REXLOG_INFO("Ironman: quit in {} (mode {} of 6); the run doesn't count", ModeName(kLegs[g_state.leg]), g_state.leg + 1);
  g_state.quit = true;
}

void BeforeStartRequest(uint8_t* base) {
  // Only granted from state 0 (sub_820334F8), so only then is it a start.
  if (!On() || g_switching.load(std::memory_order_relaxed) || LoadBE32(base, kStartState) != 0) return;
  // A new run: from the Master page, Retry or a replay. It always begins with Deadline, whatever mode the last run
  // ended in.
  StoreBE32(base, kSetupAddress, kModeSetups[kLegs[0]]);
  std::lock_guard lock(g_mutex);
  g_state = State{};
}

void AfterSimTick(PPCContext& ctx, uint8_t* base) {
  uint32_t next = 0;
  {
    std::lock_guard lock(g_mutex);
    if (!g_state.ending) return;
    g_state.ending = false;
    const std::optional<uint32_t> mode = NextMode(g_state.leg);
    if (!mode) return;
    next = *mode;
    const uint32_t record = players::kFirstRecordAddress;
    g_state.score = LoadBE64(base, record + kScoreOffset);
    g_state.multiplier = LoadBE32(base, record + players::kMultiplierOffset);
    g_state.bombs = LoadBE32(base, record + players::kBombsOffset);
    g_state.earlier += LoadF(base, kElapsedAddress);
    ++g_state.leg;
    g_state.switching = true;
    g_switching.store(true, std::memory_order_relaxed);
    REXLOG_INFO("Ironman: on to {} (mode {} of 6) with {} points, x{}, {} bombs", ModeName(next), g_state.leg + 1,
                g_state.score, g_state.multiplier, g_state.bombs);
  }
  // As the menus start a round: the setup queued, then the start asked for (only granted from state 0).
  StoreBE32(base, kStartState, 0);
  PPCContext call = ctx;
  call.r3.u64 = kModeSetups[next];
  sub_82032F90(call, base);
  uint32_t pad = LoadBE32(base, kPlayingPad);
  if (pad > 3) pad = 0;
  call = ctx;
  call.r3.u64 = pad;
  sub_820334F8(call, base);
}

bool Switching() {
  return g_switching.load(std::memory_order_relaxed);
}

void AfterRoundStart(uint8_t* base) {
  if (!Switching()) return;
  std::lock_guard lock(g_mutex);
  g_state.switching = false;
  g_switching.store(false, std::memory_order_relaxed);
  const uint32_t record = players::kFirstRecordAddress;
  const uint32_t own_bombs = LoadBE32(base, record + players::kBombsOffset);
  StoreBE64(base, record + kScoreOffset, g_state.score);
  StoreBE32(base, record + players::kMultiplierOffset, std::max<uint32_t>(g_state.multiplier, 1));
  StoreBE32(base, record + players::kBombsOffset, CarriedBombs(own_bombs, g_state.bombs));
  for (const uint32_t offset : {kBombThresholdOffset, kShipThresholdOffset}) {
    StoreBE64(base, record + offset, RaisedThreshold(LoadBE64(base, record + offset), g_state.score));
  }
  REXLOG_INFO("Ironman: {} begins: {} ships, {} bombs ({} its own), next bomb at {}, next ship at {}",
              ModeName(LoadBE32(base, kModeAddress)), LoadBE32(base, record + players::kLivesOffset),
              LoadBE32(base, record + players::kBombsOffset), own_bombs, LoadBE64(base, record + kBombThresholdOffset),
              LoadBE64(base, record + kShipThresholdOffset));
}

bool ModeEndIsRunEnd() {
  if (!On()) return true;
  std::lock_guard lock(g_mutex);
  return g_state.leg >= kLastLeg || g_state.quit;
}

bool RunCounts() {
  if (!On()) return true;
  std::lock_guard lock(g_mutex);
  return !g_state.quit;
}

bool OpenBombs(uint8_t* base) {
  if (!On() || LoadBE32(base, kSettingsBombs) != 0) return false;
  StoreBE32(base, kSettingsBombs, 1);  // read only by the bomb input and a round's start, never between
  return true;
}

void CloseBombs(uint8_t* base) {
  StoreBE32(base, kSettingsBombs, 0);
}

}  // namespace gw2::ironman

// The game asks for its round to end (r3 the reason). In Ironman, a mode's end before the last is kept from it.
REX_EXTERN(__imp__sub_82034408);
REX_HOOK_RAW(sub_82034408) {
  if (gw2::ironman::HoldRoundEnd(base, ctx.r3.u32)) return;
  __imp__sub_82034408(ctx, base);
}

// The game ends its round (r3 the reason): 2 as asked for above, 3 from the pause menu.
REX_EXTERN(__imp__sub_820335B0);
REX_HOOK_RAW(sub_820335B0) {
  gw2::ironman::OnRoundEnd(ctx.r3.u32);
  __imp__sub_820335B0(ctx, base);
}

// The game asks for a round to start (only granted from the menus' state).
REX_EXTERN(__imp__sub_820334F8);
REX_HOOK_RAW(sub_820334F8) {
  gw2::ironman::BeforeStartRequest(base);
  __imp__sub_820334F8(ctx, base);
}
