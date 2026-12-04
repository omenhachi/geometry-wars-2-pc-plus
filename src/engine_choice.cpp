#include "engine_choice.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cwctype>
#include <fstream>
#include <string>
#include <system_error>

#include <rex/cvar.h>
#include <rex/logging.h>

#if defined(_WIN32)
#include <windows.h>
#endif

REXCVAR_DEFINE_BOOL(gw2_classic_engine, false, "Launcher",
                    "Play on the Classic engine (1.5.1's) instead of PC Plus 2.0's, in case the newer one gives issues");

namespace gw2::engine_choice {
namespace {

constexpr char kMarkerName[] = "starting-2.0.txt";

std::filesystem::path g_user_data;  // 2.0's engine only (SetUserData); empty in the Classic engine
bool g_cleared = false;
#if defined(_WIN32)
HANDLE g_lock = nullptr;  // TakeLock's mutex, held by the thread that took it

// The folder's own full path, so a junction, a subst drive or a short name gives the same lock; as written if it can't
// be opened.
std::wstring FinalPath(const std::filesystem::path& folder) {
  std::error_code error;
  std::wstring path = std::filesystem::absolute(folder, error).lexically_normal().wstring();
  HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (handle != INVALID_HANDLE_VALUE) {
    wchar_t final_path[1024];
    const DWORD length = GetFinalPathNameByHandleW(handle, final_path, 1024, FILE_NAME_NORMALIZED);
    if (length > 0 && length < 1024) path.assign(final_path, length);
    CloseHandle(handle);
  }
  return path;
}
#endif

}  // namespace

bool ClassicChosen() {
  return REXCVAR_GET(gw2_classic_engine);
}

void MarkStarting(const std::filesystem::path& user_data) {
  std::error_code error;
  std::filesystem::create_directories(user_data, error);
  std::ofstream(user_data / kMarkerName, std::ios::trunc)
      << "PC Plus 2.0 is starting. It removes this file when its main menu shows.\n";
}

bool DidNotStartLastTime(const std::filesystem::path& user_data) {
  std::error_code error;
  return std::filesystem::exists(user_data / kMarkerName, error);
}

bool StartingNow(const std::filesystem::path& user_data) {
  std::error_code error;
  const auto written = std::filesystem::last_write_time(user_data / kMarkerName, error);
  return !error && std::filesystem::file_time_type::clock::now() - written < std::chrono::seconds(30);
}

void ClearStarting(const std::filesystem::path& user_data) {
  std::error_code error;
  std::filesystem::remove(user_data / kMarkerName, error);
}

void SetUserData(std::filesystem::path user_data) {
  g_user_data = std::move(user_data);
}

void OnMainMenu() {
  if (g_cleared || g_user_data.empty()) return;
  g_cleared = true;
  ClearStarting(g_user_data);
}

bool TakeLock(const std::filesystem::path& user_data, int wait_ms) {
#if defined(_WIN32)
  // Named after the save folder (FNV-1a of its full path, lower case), so copies of PC Plus in other folders, with
  // their own saves, never wait on each other.
  std::wstring path = FinalPath(user_data);
  while (!path.empty() && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
  std::transform(path.begin(), path.end(), path.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
  uint64_t hash = 14695981039346656037ull;
  for (const wchar_t c : path) {
    hash = (hash ^ uint64_t(c)) * 1099511628211ull;
  }
  wchar_t name[64];
  swprintf(name, 64, L"Local\\GW2PCPlus-Engine-%016llx", static_cast<unsigned long long>(hash));
  HANDLE lock = CreateMutexW(nullptr, FALSE, name);
  if (!lock) return true;  // no lock to be had: never stop the game for it
  const DWORD waited = WaitForSingleObject(lock, DWORD(std::max(wait_ms, 0)));
  if (waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED) {
    g_lock = lock;  // held until ReleaseLock or the end of this process
    return true;
  }
  CloseHandle(lock);
  return false;
#else
  (void)user_data;
  (void)wait_ms;
  return true;
#endif
}

void ReleaseLock() {
#if defined(_WIN32)
  if (!g_lock) return;
  ReleaseMutex(g_lock);
  CloseHandle(g_lock);
  g_lock = nullptr;
#endif
}

}  // namespace gw2::engine_choice
