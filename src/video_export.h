#pragma once

// Video export (video_export.cpp): --gw2_export_video=<replay file> plays that replay as soon as the menus are up and
// writes what it shows and plays to an .mp4 (--gw2_export_out), through Windows' own H.264 and AAC encoders. The
// picture is the game's own output, before any of our overlays are drawn on it; the sound is the game's own mix, as
// it leaves for the speakers.
//
// It runs at the game's own speed: a ten-minute run takes ten minutes. --gw2_export_hidden keeps its window out of
// sight, so a copy of the game can export in the background while the player plays in another.

#include <cstdint>

#include <rex/ppc/context.h>

namespace rex::ui {
class Presenter;
}

namespace gw2::video_export {

// True when this run of the game is an export (--gw2_export_video is set).
bool Requested();

// Once the presenter exists (OnPostSetup).
void SetPresenter(rex::ui::Presenter* presenter);
// The window to keep hidden with --gw2_export_hidden.
void SetWindow(void* native_window_handle);

// Every frame (the pad poll, demo.cpp).
void EachFrame(const uint8_t* base);

}  // namespace gw2::video_export
