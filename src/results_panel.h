#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace rex::ui {
class ImGuiDrawer;
}

namespace gw2 {

// The results screen after a single-player run (results_panel.cpp), shown while gw2_results_screen is on.
void CreateResultsPanel(rex::ui::ImGuiDrawer* drawer);

// While results are up, LB (1 on the keyboard) or F5 shows or hides them, and the choice is kept with `save`.
// A line shown at the bottom left while results are up (the Experimental build's "this run isn't posted"). Call before
// the first run.
void SetResultsFootnote(std::string text);

// The game's text `id` (the game thread's): while the breakdown fills the Game Over boxes, their banners' words (in
// guest memory), else nullopt.
std::optional<uint32_t> ResultsText(uint8_t* base, uint32_t id);

void SetResultsScreenSaver(std::function<void(std::string_view key, std::string value)> save);
// The game read pad `user` into `state` (XInputGetState): a new LB press while results are up asks for the toggle.
void FilterResultsPad(const uint8_t* base, uint32_t user, uint32_t state);

}  // namespace gw2
