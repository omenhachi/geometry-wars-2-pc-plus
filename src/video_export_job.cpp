#include "video_export_job.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>
#include <system_error>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "launcher_settings.h"
#include "updater/update_paths.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#endif

REXCVAR_DEFINE_STRING(gw2_test_videos_folder, "", "Geometry Wars", "Testing: where videos go in place of the Videos folder");

namespace gw2::video_export::job {
namespace {

using Clock = std::chrono::steady_clock;

std::mutex g_mutex;
State g_state;
std::filesystem::path g_part;      // the video while it is being made
std::filesystem::path g_progress;  // the copy's progress file
Clock::time_point g_next_read{};
// For the watchdog: the progress as last read, and when it last changed.
std::string g_last_progress;
Clock::time_point g_progress_changed{};
// A copy whose progress stands still this long is stuck (a dialog, a GPU fault): it is closed and the video given up.
constexpr auto kStallLimit = std::chrono::seconds(60);
bool g_swept = false;
// For the time left: when recording was first seen, and how far it had got.
Clock::time_point g_rate_from{};
uint32_t g_rate_ticks = 0;
bool g_rate_started = false;

#if defined(_WIN32)
HANDLE g_process = nullptr;
HANDLE g_job = nullptr;  // closes the copy if this one closes
HDESK g_desktop = nullptr;  // the copy's own desktop, never shown: its window can't flash up over anything

std::filesystem::path VideosFolder() {
  if (const std::string test = REXCVAR_GET(gw2_test_videos_folder); !test.empty()) {
    return std::filesystem::path(std::u8string(test.begin(), test.end()));
  }
  PWSTR path = nullptr;
  std::filesystem::path folder;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &path))) folder = path;
  CoTaskMemFree(path);
  return folder.empty() ? folder : folder / "Geometry Wars 2";
}

std::wstring Quote(const std::wstring& text) { return L"\"" + text + L"\""; }

void CloseProcess() {
  if (g_process) CloseHandle(g_process);
  if (g_job) CloseHandle(g_job);  // kills the copy if it is still running
  if (g_desktop) CloseDesktop(g_desktop);
  g_process = nullptr;
  g_job = nullptr;
  g_desktop = nullptr;
}
#endif

// A path from UTF-8 text (titles hold custom mode names, which may be in any script).
std::filesystem::path FromUtf8(const std::string& text) {
  return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// Removes parts left by an export that never finished (the game closed while it ran, and the copy closed with it).
void SweepParts(const std::filesystem::path& videos) {
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(videos, error)) {
    if (entry.path().extension() == ".part" && entry.path().stem().extension() == ".mp4") {
      std::filesystem::remove(entry.path(), error);
    }
  }
}

// A file name Windows takes: the title without the characters it refuses.
std::string SafeName(std::string title) {
  for (char& c : title) {
    if (std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos || static_cast<unsigned char>(c) < 32) c = ' ';
  }
  return title;
}

void Forget(Kind kind) {
  std::error_code error;
  if (!g_part.empty()) std::filesystem::remove(g_part, error);
  g_part.clear();
  g_state.kind = kind;
}

}  // namespace

std::filesystem::path g_exporter;  // SetExporter; empty for this exe

void SetExporter(std::filesystem::path exe) {
  g_exporter = std::move(exe);
}

bool Available() {
#if defined(_WIN32)
  std::error_code error;
  return g_exporter.empty() || std::filesystem::is_regular_file(g_exporter, error);
#else
  return false;
#endif
}

bool Start(const std::filesystem::path& demos, const std::string& replay, const std::string& title) {
#if defined(_WIN32)
  std::lock_guard lock(g_mutex);
  if (g_state.kind == Kind::kStarting || g_state.kind == Kind::kRecording) return false;
  CloseProcess();
  const std::filesystem::path root = demos.parent_path();
  const std::filesystem::path work = root / "video-export";
  const std::filesystem::path videos = VideosFolder();
  std::error_code error;
  std::filesystem::create_directories(work, error);
  std::filesystem::create_directories(videos, error);
  if (videos.empty() || error) {
    REXLOG_WARN("Video export: no videos folder ({})", error.message());
    g_state = {Kind::kFailed, replay};
    return false;
  }
  SweepParts(videos);
  // The player's settings, so the video looks like their game, and their custom modes, so their replays can play.
  const std::filesystem::path settings = LauncherSettingsPath(work);
  std::filesystem::create_directories(settings.parent_path(), error);
  std::filesystem::copy_file(LauncherSettingsPath(root), settings, std::filesystem::copy_options::overwrite_existing,
                             error);
  std::filesystem::remove_all(work / "mods", error);
  std::filesystem::copy(root / "mods", work / "mods", std::filesystem::copy_options::recursive, error);

  // Named after the run, never over another video.
  std::filesystem::path video = videos / FromUtf8(SafeName(title) + ".mp4");
  for (int n = 2; std::filesystem::exists(video, error); ++n) {
    video = videos / FromUtf8(SafeName(title) + " (" + std::to_string(n) + ").mp4");
  }
  g_part = video;
  g_part += ".part";
  g_progress = work / "progress.txt";
  std::filesystem::remove(g_progress, error);

  wchar_t own[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, own, MAX_PATH);
  const std::wstring exe = g_exporter.empty() ? std::wstring(own) : g_exporter.wstring();
  std::wstring command = Quote(exe);
  for (const std::wstring& arg :
       {L"--user_data_root=" + work.wstring(), std::wstring(L"--gw2_skip_launcher=true"), std::wstring(L"--audio_mute=true"),
        std::wstring(L"--gw2_online_leaderboards=false"), std::wstring(L"--gw2_share_replays=false"),
        std::wstring(L"--gw2_player_name_asked=true"), std::wstring(L"--fullscreen=false"),
        std::wstring(L"--window_width=640"), std::wstring(L"--window_height=360"),
        // 720p whatever the player renders at: quick to copy back every frame, and the size videos are shared at.
        std::wstring(L"--resolution_scale=1"), std::wstring(L"--gw2_internal_render_scale=100"),
        L"--gw2_export_video=" + (demos / replay).wstring(), L"--gw2_export_out=" + g_part.wstring(),
        L"--gw2_export_progress=" + g_progress.wstring(), std::wstring(L"--gw2_export_hidden=true")}) {
    command += L" " + Quote(arg);
  }
  // On this copy's own monitor: the window shows for a moment before it hides, over the game rather than anything else.
  if (const std::string monitor = rex::cvar::GetFlagByName("monitor"); !monitor.empty()) {
    command += L" " + Quote(L"--monitor=" + std::wstring(monitor.begin(), monitor.end()));
  }

  g_job = CreateJobObjectW(nullptr, nullptr);
  if (g_job) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
  }
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  // The copy's window would otherwise show for a moment as it starts, before it hides itself.
  wchar_t desktop_name[] = L"GW2VideoExport";
  std::wstring desktop_path = L"WinSta0\\";
  desktop_path += desktop_name;
  g_desktop = CreateDesktopW(desktop_name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
  if (g_desktop) startup.lpDesktop = desktop_path.data();
  startup.dwFlags = STARTF_USESHOWWINDOW;
  startup.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION process{};
  const std::wstring folder = std::filesystem::path(exe).parent_path().wstring();
  // Below the player's own game, so a run they play while it records keeps its frames (the video's frames are stamped
  // with game ticks, so a slow copy costs it nothing but time).
  if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS,
                      nullptr, folder.c_str(), &startup, &process)) {
    REXLOG_WARN("Video export: the copy of the game could not start ({})", GetLastError());
    CloseProcess();
    g_state = {Kind::kFailed, replay};
    return false;
  }
  if (g_job) AssignProcessToJobObject(g_job, process.hProcess);
  ResumeThread(process.hThread);
  CloseHandle(process.hThread);
  g_process = process.hProcess;
  g_state = {Kind::kStarting, replay};
  g_state.video = video;
  g_rate_started = false;
  g_next_read = Clock::now();
  g_last_progress.clear();
  g_progress_changed = Clock::now();
  REXLOG_INFO("Video export: making {} from {}", trg::update::Utf8Path(video), replay);
  return true;
#else
  (void)demos, (void)replay, (void)title;
  return false;
#endif
}

void Cancel() {
#if defined(_WIN32)
  std::lock_guard lock(g_mutex);
  if (g_state.kind != Kind::kStarting && g_state.kind != Kind::kRecording) return;
  if (g_process) {
    TerminateProcess(g_process, 1);
    WaitForSingleObject(g_process, 5000);  // so its part of the video can be thrown away
  }
  CloseProcess();
  Forget(Kind::kCancelled);
  REXLOG_INFO("Video export: cancelled");
#endif
}

State Poll() {
  std::lock_guard lock(g_mutex);
#if defined(_WIN32)
  if (!g_swept) {  // once a session: a part left when the game last closed mid-video
    g_swept = true;
    if (const std::filesystem::path videos = VideosFolder(); !videos.empty()) SweepParts(videos);
  }
  if ((g_state.kind != Kind::kStarting && g_state.kind != Kind::kRecording) || Clock::now() < g_next_read) {
    return g_state;
  }
  const auto now = Clock::now();
  g_next_read = now + std::chrono::milliseconds(250);
  // Whether the copy has exited first, then its progress: read the other way round, a copy that wrote "finished" and
  // closed in between would look like one that stopped partway, and its video would be thrown away.
  const bool exited = g_process && WaitForSingleObject(g_process, 0) == WAIT_OBJECT_0;
  std::string state, line;
  uint32_t done = 0, total = 0;
  {
    std::ifstream in(g_progress);
    std::getline(in, line);
    std::istringstream(line) >> state >> done >> total;
  }
  if (line != g_last_progress) {
    g_last_progress = line;
    g_progress_changed = now;
  } else if (!exited && now - g_progress_changed > kStallLimit) {
    REXLOG_WARN("Video export: the copy stopped making progress ({}), so it was closed", line.empty() ? "none" : line);
    if (g_process) {
      TerminateProcess(g_process, 1);
      WaitForSingleObject(g_process, 5000);
    }
    CloseProcess();
    Forget(Kind::kFailed);
    return g_state;
  }
  if (state == "recording" && total > 0) {
    if (!g_rate_started) {
      g_rate_started = true;
      g_rate_from = now;
      g_rate_ticks = done;
    }
    g_state.kind = Kind::kRecording;
    g_state.fraction = std::clamp(float(done) / float(total), 0.0f, 1.0f);
    // At the copy's own pace once it is under way (the game's speed: 60 ticks a second when nothing holds it up).
    const float seconds = std::chrono::duration<float>(now - g_rate_from).count();
    const float rate = seconds > 2.0f && done > g_rate_ticks ? float(done - g_rate_ticks) / seconds : 60.0f;
    g_state.seconds_left = float(total - std::min(done, total)) / std::max(rate, 1.0f);
  }
  if (exited) {
    CloseProcess();
    std::error_code error;
    if ((state == "finished" || state == "out-of-step") && std::filesystem::exists(g_part, error)) {
      std::filesystem::rename(g_part, g_state.video, error);
      if (!error) {
        g_part.clear();
        g_state.kind = state == "finished" ? Kind::kDone : Kind::kOutOfStep;
        REXLOG_INFO("Video export: {} is ready", trg::update::Utf8Path(g_state.video));
        return g_state;
      }
    }
    REXLOG_WARN("Video export: the copy stopped without a video ({})", state.empty() ? "no progress" : state);
    Forget(Kind::kFailed);
  }
#endif
  return g_state;
}

void ShowVideo() {
#if defined(_WIN32)
  std::filesystem::path video;
  {
    std::lock_guard lock(g_mutex);
    video = g_state.video;
  }
  if (video.empty()) return;
  const std::wstring args = L"/select," + Quote(video.wstring());
  ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
#endif
}

}  // namespace gw2::video_export::job
