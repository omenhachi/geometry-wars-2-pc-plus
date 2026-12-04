#pragma once

#include <functional>

namespace rex::kernel {
class TitleRuntime;
}
namespace rex::ui {
class IUISystem;
}

namespace gw2 {

// Shows or hides the PC Plus achievements panel (UI thread). `request_close` runs when Escape is pressed in it.
void ShowAchievementsPanel(rex::ui::IUISystem& ui, rex::kernel::TitleRuntime& title, bool visible,
                           std::function<void()> request_close);

// The game-styled "Achievement unlocked" toast, in place of the SDK's (UI thread, once the title is up).
void InstallAchievementToast(rex::ui::IUISystem& ui, rex::kernel::TitleRuntime& title);

}  // namespace gw2
