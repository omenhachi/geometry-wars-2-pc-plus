// Where 2.0's engine (ReXGlue 0.12) reads and writes. Packaged, it lives in <PC Plus>\experimental\ (the folder name
// the updater already knows) and uses PC Plus's one user_data, the same save and settings as the Classic engine; only
// one engine runs at a time. Run from anywhere else (a build folder), it uses its own user_data.
#pragma once

#include <filesystem>

#include <rex/platform/file.h>

namespace gw2::experimental {

inline std::filesystem::path OwnUserData() { return rex::platform::GetExecutableFolder() / "user_data"; }

// The PC Plus folder: the parent of experimental\ when packaged, else this exe's own folder.
inline std::filesystem::path MainFolder() {
  std::filesystem::path exe = rex::platform::GetExecutableFolder();
  if (exe.filename().empty()) exe = exe.parent_path();
  return exe.filename() == "experimental" ? exe.parent_path() : exe;
}

inline bool Packaged() { return MainFolder() != rex::platform::GetExecutableFolder(); }

// The save, Pilot, replays, mods and settings: PC Plus's user_data when packaged.
inline std::filesystem::path MainUserData() { return Packaged() ? MainFolder() / "user_data" : OwnUserData(); }

// The game files the launcher installed (<PC Plus>\game), mounted read only.
inline std::filesystem::path GameFolder() { return MainFolder() / "game"; }

}  // namespace gw2::experimental
