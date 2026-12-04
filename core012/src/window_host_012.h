// The game window on ReXGlue 0.12: window_host.h's functions for the PC Plus files, on 0.12's UI and input systems.
#pragma once

#include <rex/hid/input_system.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

namespace gw2 {
// Once the UI is up (the app's OnInit). The three outlive the title.
void AttachWindowHost012(rex::ui::IUISystem& ui, rex::hid::IInputSystem& input, rex::SettingsRegistry& settings);
void DetachWindowHost012();
}  // namespace gw2
