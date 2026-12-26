#include "online/client/ui/nhl_icon_passing.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <string>
#include <system_error>

#include "shared/gameplay/icon_passing.h"
#include "shared/input/ps_buttons.h"

namespace nhl::ui {
using namespace nhl::icon_passing;

ImTextureID NhlIconPassing::PictureOf(int button, bool playstation) {
  Picture& p = pictures_[playstation][button];
  if (!drawer_ || !drawer_->immediate_drawer()) return {};
  if (!p.asked) {
    p.asked = true;
    try {
      p.pending = std::async(std::launch::async, branding::LoadMenuImage,
                             std::string("external/ion_sports07/platform/proxy/art/") + "abxy"[button] + ".big", playstation);
    } catch (const std::system_error&) {
    }
  }
  if (p.pending.valid() && p.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    const branding::MenuImage image = p.pending.get();
    if (!image.rgba.empty())
      p.texture = drawer_->immediate_drawer()->CreateTexture(image.width, image.height, rex::ui::ImmediateTextureFilter::kLinear,
                                                             false, image.rgba.data());
  }
  return p.texture ? reinterpret_cast<ImTextureID>(p.texture.get()) : ImTextureID{};
}

void NhlIconPassing::OnDraw(ImGuiIO& io) {
  if (!Enabled()) return;
  const bool playstation = ps_buttons::PlayStationPad();
  for (int button = 0; button < 4; ++button) PictureOf(button, playstation);  // there before RT is
  std::array<Icon, 8> icons;
  const int count = Shown(icons);
  if (!count) return;
  ImDrawList* d = ImGui::GetForegroundDrawList();
  const float s = std::clamp(io.DisplaySize.y / 1080.0f, 0.4f, 4.0f), r = 20 * s, edge = r + 14 * s;
  for (int i = 0; i < count; ++i) {
    const Icon& icon = icons[size_t(i)];
    const ImTextureID picture = PictureOf(icon.button == kA ? 0 : icon.button == kB ? 1 : icon.button == kX ? 2 : 3, playstation);
    if (!picture) continue;
    // Above the head; a teammate out of the picture keeps his button at the edge.
    const ImVec2 c(std::clamp((icon.x + 1) / 2 * io.DisplaySize.x, edge, io.DisplaySize.x - edge),
                   std::clamp((1 - icon.y) / 2 * io.DisplaySize.y - r - 8 * s, edge, io.DisplaySize.y - edge));
    const float size = icon.pressed ? r * 1.2f : r;
    d->AddCircleFilled(ImVec2(c.x, c.y + 2 * s), size + 2 * s, IM_COL32(0, 0, 0, 90));
    d->AddImage(picture, ImVec2(c.x - size, c.y - size), ImVec2(c.x + size, c.y + size));
    if (icon.pressed) d->AddCircle(c, size + 2 * s, IM_COL32(255, 255, 255, 150), 0, 2 * s);
    if (icon.held > 0) {  // towards a saucer pass
      d->PathArcTo(c, size + 5 * s, -1.5708f, -1.5708f + 6.2832f * icon.held);
      d->PathStroke(IM_COL32(255, 255, 255, 240), 0, 3.5f * s);
    }
  }
}

}  // namespace nhl::ui
