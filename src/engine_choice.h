// Which engine plays: PC Plus 2.0's (ReXGlue 0.12, in <PC Plus>\experimental) unless the player picks the Classic
// engine (1.5.1's ReXGlue 0.10, the launcher's own exe). Also the marker that tells the launcher when 2.0 did not start,
// and the lock that keeps one engine at a time on one save.
#pragma once

#include <filesystem>

namespace gw2::engine_choice {

inline constexpr char kClassicEngineKey[] = "gw2_classic_engine";

// The launcher's Classic Engine row: off (the default) plays on 2.0's engine.
bool ClassicChosen();

// The launcher writes the marker as it starts 2.0's engine; 2.0 removes it the first time its main menu shows. Still
// there at the next start, 2.0 did not start last time, so the launcher opens and says so, once.
void MarkStarting(const std::filesystem::path& user_data);
bool DidNotStartLastTime(const std::filesystem::path& user_data);
// A marker under half a minute old: another start is handing over to 2.0 right now (a double-click), not a failure.
bool StartingNow(const std::filesystem::path& user_data);
void ClearStarting(const std::filesystem::path& user_data);

// 2.0's engine: where its marker is (set once at start), and the call each frame its main menu shows.
void SetUserData(std::filesystem::path user_data);
void OnMainMenu();

// One engine at a time on a save: a lock named after the save folder, kept until the process ends. Waits up to
// `wait_ms` for an engine that is closing (the launcher hands over to 2.0 as it exits). False while another holds it.
bool TakeLock(const std::filesystem::path& user_data, int wait_ms);
// Lets the lock go before this process hands over to the other engine (on the thread that took it), so the other
// never waits on this one's shutdown.
void ReleaseLock();

}  // namespace gw2::engine_choice
