#pragma once
// The buttons over the teammates while RT is down (shared/gameplay/icon_passing.h).
#include <imgui.h>
#include <rex/ui/imgui_dialog.h>

namespace nhl::ui {
class NhlIconPassing : public rex::ui::ImGuiDialog {
 public:
  explicit NhlIconPassing(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override;
};
}  // namespace nhl::ui
