// Compatibility: the adapter that shows a 0.10-style ImGuiDialog as a 0.12 dialog.
#include <memory>

#include <rex/ui/imgui_dialog.h>

namespace rex::ui {

class DialogAdapter final : public DialogBase {
 public:
  explicit DialogAdapter(ImGuiDialog* dialog) : dialog_(dialog) {}
  bool Draw(ImGuiIO& io) override {
    dialog_->OnDraw(io);
    return !dialog_->close_pending_;
  }
  void OnShow() override { dialog_->OnShow(); }
  void OnClose() override {
    dialog_->OnClose();
    delete dialog_;
    dialog_ = nullptr;
  }

 private:
  ImGuiDialog* dialog_;
};

void ImGuiDrawer::AddDialog(ImGuiDialog* dialog) {
  IUISystem* ui = &ui_;
  ui->PostTask([ui, dialog] { ui->AddDialog(std::make_unique<DialogAdapter>(dialog)); });
}

}  // namespace rex::ui
