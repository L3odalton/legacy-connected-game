#pragma once
// The buttons over the teammates while RT is down (shared/gameplay/icon_passing.h).
#include <future>
#include <memory>

#include <imgui.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/immediate_drawer.h>

#include "shared/frontend/branding.h"

namespace nhl::ui {
class NhlIconPassing : public rex::ui::ImGuiDialog {
 public:
  explicit NhlIconPassing(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer), drawer_(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  // The same pictures as in the menus (shared/input/ps_buttons.h), read off the render thread.
  struct Picture {
    std::future<branding::MenuImage> pending;
    std::unique_ptr<rex::ui::ImmediateTexture> texture;
    bool asked = false;
  };
  ImTextureID PictureOf(int button, bool playstation);

  rex::ui::ImGuiDrawer* drawer_;
  Picture pictures_[2][4];
};
}  // namespace nhl::ui
