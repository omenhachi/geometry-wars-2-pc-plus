// E1 build: stand-ins for 1.5.1 code not (yet) in the ReXGlue 0.12 build. Each says what it stands in for and does
// what the real code does when its feature is off.
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <rex/platform/file.h>
#include <rex/ppc/context.h>

#include "active_log.h"
#include "paths_012.h"
#include "custom_modes_menu.h"
#include "online_leaderboard.h"
#include "replays_menu.h"
#include "video_export_job.h"

// --- Videos are made by the Classic engine (video_export_job.cpp, SetExporter in main.cpp): it reads its frames back,
// which this engine has no way to yet. Nothing is recorded here.
namespace gw2::video_export {
void EachFrame(const uint8_t*) {}  // the replay hook calls it; nothing is exported here
}  // namespace gw2::video_export

// --- 0.12's logger keeps its file's name to itself: this run's log is the newest pcplus-2.0_NNN.log in <PC Plus>\logs
// (main.cpp) written in the last minute (only one engine runs at a time), found once. Crash reports append to it.
namespace gw2 {
std::filesystem::path ActiveLogFile() {
  static const std::filesystem::path found = [] {
    std::error_code ec;
    std::filesystem::path newest;
    std::filesystem::file_time_type newest_time{};
    for (const auto& entry : std::filesystem::directory_iterator(experimental::MainFolder() / "logs", ec)) {
      if (entry.path().extension() != ".log" || !entry.path().filename().string().starts_with("pcplus-2.0")) continue;
      const auto time = entry.last_write_time(ec);
      if (!ec && (newest.empty() || time > newest_time)) {
        newest = entry.path();
        newest_time = time;
      }
    }
    const bool recent = std::filesystem::file_time_type::clock::now() - newest_time < std::chrono::minutes(1);
    return recent ? newest : std::filesystem::path();
  }();
  return found;
}
}  // namespace gw2

// --- The session-log handoff belongs to the 0.10 launcher's restart (RelaunchSelf); Experimental keeps its own log.
namespace gw2 {
void BeginSessionLogHandoff() {}
void CancelSessionLogHandoff() {}
}  // namespace gw2
