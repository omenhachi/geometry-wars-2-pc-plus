#pragma once

// Replays (demo.cpp): every single-player run is recorded to <user_data>/demos, and a saved one can be watched. While
// one plays, Watching() is true and nothing of it counts: no score is kept or sent, and nothing unlocks or saves.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <rex/ppc/context.h>

#include "boards.h"

namespace gw2::demo {

// Where replays are saved: <user_data>/demos.
void SetFolder(std::filesystem::path folder);
std::filesystem::path Folder();

// True from the moment a replay starts until the game has written its round's score (the Game Over screen is a menu,
// and the score is written from it), or the main menu shows, or another round starts.
bool Watching();

// The game wrote a finished round's score (XSessionWriteStats, live_fix.cpp), after deciding how it counts: a replay's
// round may end now.
void OnScoreWritten();

// How the run being played counts (boards.h): a replay or a custom mode not at all, a Master mode on its own board
// only, and anything else officially.
boards::Counting HowRunCounts();

enum class WatchResult { kStarted, kUnreadable, kNewer, kOtherVersion, kOtherGame };
// Plays a saved replay: its mode starts from the menus on the next frame.
WatchResult Watch(const std::filesystem::path& path);
// Plays a replay held in memory, as one downloaded from the online boards.
WatchResult Watch(const std::vector<uint8_t>& bytes);

struct ReplayStatus {
  bool watching = false;
  uint32_t mode = 0;
  std::string player_name;
  uint32_t tick = 0;
  uint32_t ticks = 0;
  bool out_of_step = false;
  uint32_t out_of_step_tick = 0;
  bool stopped = false;  // the viewer stopped it: the rest of the round is theirs, and counts for nothing
  // A Sequence replay recorded before 2.0.1, which kept no music waits: it drifts at its first level change.
  bool before_music_waits = false;
};
ReplayStatus Status();

// The game's events, from the hooks that wrap them.
// Before the round setup (sub_8203E538): a new recording, or the replay's starting state put back.
void BeforeRoundStart(PPCContext& ctx, uint8_t* base);
// Just before each simulation tick (sub_820366A0): its step and pads, recorded or played.
void BeforeSimTick(uint8_t* base);
void OnSimTick(uint8_t* base);
// After the frame's pad poll (sub_82038300) filled the slots, and on the game thread a requested replay starts.
void AfterPadPoll(uint8_t* base);
void StartRequested(PPCContext& ctx, uint8_t* base);
// Player::Fire, with the aim direction it is about to use.
void OnFire(uint8_t* base, uint32_t player, uint32_t direction);
// One of Sequence's checks of the music position (seconds): recorded, or answered from the replay.
float OnMusicCheck(uint8_t* base, float position);
// The run finished (run_stats_hooks.cpp): a recording is saved.
void OnRunEnd(const uint8_t* base);

// F9 watches the newest replay while gw2_replay_test_keys is on.
void RegisterKeys();

}  // namespace gw2::demo
