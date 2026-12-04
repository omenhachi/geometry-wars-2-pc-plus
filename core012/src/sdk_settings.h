// The 0.10 SDK settings a player's settings.toml holds (the launcher writes them), as ReXGlue 0.12 settings.
#pragma once
#include <string>
#include <utility>
#include <vector>

#include <rex/settings_registry.h>

namespace gw2 {
// Sets each value whose 0.12 counterpart is known, in the player's file layer; logs the rest once as not used.
void ApplySdkSettings(rex::SettingsRegistry& settings, const std::vector<std::pair<std::string, std::string>>& values);
}  // namespace gw2
