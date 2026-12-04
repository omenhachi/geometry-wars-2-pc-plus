#pragma once

// The player's side of video export: Watch replays starts a hidden copy of the game (video_export.cpp) that plays a
// replay and writes it to Videos\Geometry Wars 2, then follows its progress. One video at a time.
//
// The copy is kept apart from the player's save: it runs in a work folder of its own (user_data\video-export), with a
// copy of the player's settings (so the video looks like their game) and custom modes (so their replays can play), and
// it is offline and muted. If this copy of the game closes, the export closes with it.

#include <filesystem>
#include <string>

namespace gw2::video_export::job {

// Whether this build can make videos (Windows, with its exporter there).
bool Available();
// The game exe that makes the videos: this one unless set. PC Plus 2.0's engine sets the Classic engine's, which can
// read its frames back.
void SetExporter(std::filesystem::path exe);

enum class Kind {
  kIdle,       // nothing started this session
  kStarting,   // the copy is starting
  kRecording,  // `fraction` of the way through
  kDone,       // `video` is ready
  kOutOfStep,  // `video` is ready, but the replay left its run partway
  kFailed,
  kCancelled,
};

struct State {
  Kind kind = Kind::kIdle;
  std::string replay;           // the replay's file name in the demos folder
  float fraction = 0.0f;        // while recording
  float seconds_left = 0.0f;    // while recording
  std::filesystem::path video;  // when done
};

// Starts a video of `replay` (a file in `demos`, the player's replays folder), named after `title`. False when one is
// already being made, or the copy could not be started.
bool Start(const std::filesystem::path& demos, const std::string& replay, const std::string& title);
// Stops the video being made and throws its part away.
void Cancel();
// The latest state; cheap enough for every frame.
State Poll();
// Opens the videos folder with the last video selected.
void ShowVideo();

}  // namespace gw2::video_export::job
