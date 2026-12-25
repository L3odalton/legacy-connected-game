// How far the preparation of the stored shaders is, shown while it runs before the game starts.

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <utility>

#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#include "online/client/ui/nhl_chat_overlay.h"
#include "shared/renderer/core/rinkside_style.h"

namespace nhl::ui {

class ShaderProgressDialog : public rex::ui::ImGuiDialog {
 public:
  // done, total; total 0 while it is not known.
  using Progress = std::function<std::pair<uint32_t, uint32_t>()>;

  ShaderProgressDialog(rex::ui::ImGuiDrawer* drawer, Progress progress)
      : rex::ui::ImGuiDialog(drawer), progress_(std::move(progress)) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    // Usually done sooner: only the first start with a driver takes long.
    if (std::chrono::steady_clock::now() - start_ < std::chrono::milliseconds(500)) return;
    const auto [done, total] = progress_();
    if (!total) return;
    if (!shown_) {
      shown_ = true;
      REXLOG_INFO("[shaders] progress shown at {} / {}", done, total);
    }
    char text[64];
    std::snprintf(text, sizeof(text), "Preparing shaders %u / %u", std::min(done, total), total);
    ImFont* font = ChatFont() ? ChatFont() : ImGui::GetFont();
    const float size = std::max(16.0f, io.DisplaySize.y / 36.0f);
    const ImVec2 extent = font->CalcTextSizeA(size, 1e9f, 0.0f, text);
    ImGui::GetForegroundDrawList()->AddText(
        font, size, ImVec2((io.DisplaySize.x - extent.x) * 0.5f, (io.DisplaySize.y - extent.y) * 0.5f),
        rinkside::U32(rinkside::DarkPalette().ink), text);
  }

 private:
  const std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
  const Progress progress_;
  bool shown_ = false;
};

}  // namespace nhl::ui
