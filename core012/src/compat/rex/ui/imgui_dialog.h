// Compatibility: 0.10's ImGuiDialog on 0.12. The constructor adds the dialog to the drawer, OnDraw runs every UI frame,
// and Close() ends it after the frame it was called in (OnClose, then delete), as in 0.10.
#pragma once

#include <imgui.h>

#include <rex/ui/imgui_drawer.h>

namespace rex::ui {

class ImGuiDialog {
 public:
  virtual ~ImGuiDialog() = default;

 protected:
  explicit ImGuiDialog(ImGuiDrawer* drawer) : drawer_(drawer) {
    if (drawer_) drawer_->AddDialog(this);
  }
  ImGuiDrawer* imgui_drawer() const { return drawer_; }
  ImGuiIO& GetIO() { return ImGui::GetIO(); }
  void Close() { close_pending_ = true; }
  virtual void OnShow() {}
  virtual void OnClose() {}
  virtual void OnDraw(ImGuiIO& io) { (void)io; }

 private:
  friend class DialogAdapter;
  ImGuiDrawer* drawer_ = nullptr;
  bool close_pending_ = false;
};

}  // namespace rex::ui
