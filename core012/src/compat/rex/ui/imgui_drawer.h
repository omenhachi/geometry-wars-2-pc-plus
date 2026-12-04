// Compatibility: 0.10's ImGuiDrawer, which drew the app's ImGui dialogs, as a handle on 0.12's UI system. The PC Plus
// overlays and menus keep their 0.10 shape (an ImGuiDialog constructed with the drawer); imgui_dialog.h adapts each
// one to a 0.12 dialog.
#pragma once

#include <imgui.h>

#include <rex/ui/ui_system.h>

namespace rex::ui {

class ImGuiDialog;

class ImGuiDrawer {
 public:
  explicit ImGuiDrawer(IUISystem& ui) : ui_(ui) {}
  ImGuiIO& GetIO() { return ui_.GetImGuiIO(); }
  ui::Style& style() { return ui_.GetStyle(); }
  bool HasDialogs() const { return ui_.HasDialogs(); }
  // Shows the dialog from its next frame, on the UI thread. The UI system then owns it: it is deleted after Close().
  void AddDialog(ImGuiDialog* dialog);
  IUISystem& ui() { return ui_; }

 private:
  IUISystem& ui_;
};

}  // namespace rex::ui
