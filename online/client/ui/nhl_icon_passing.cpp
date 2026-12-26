#include "online/client/ui/nhl_icon_passing.h"

#include <algorithm>
#include <array>
#include <cfloat>

#include "online/client/ui/nhl_chat_overlay.h"
#include "shared/gameplay/icon_passing.h"
#include "shared/input/ps_buttons.h"

namespace nhl::ui {
namespace {
using namespace nhl::icon_passing;

// A PlayStation shape, its lines inside radius r.
void Shape(ImDrawList* d, uint16_t button, ImVec2 c, float r, float line, ImU32 colour) {
  if (button == kA) {  // cross
    const float k = r * 0.72f;
    d->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), colour, line);
    d->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), colour, line);
  } else if (button == kB) {
    d->AddCircle(c, r * 0.86f, colour, 0, line);
  } else if (button == kX) {  // square
    const float k = r * 0.72f;
    d->AddRect(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), colour, 0, 0, line);
  } else {
    d->AddTriangle(ImVec2(c.x, c.y - r * 0.95f), ImVec2(c.x + r * 0.9f, c.y + r * 0.62f),
                   ImVec2(c.x - r * 0.9f, c.y + r * 0.62f), colour, line);
  }
}
}  // namespace

void NhlIconPassing::OnDraw(ImGuiIO& io) {
  std::array<Icon, 8> icons;
  const int count = Shown(icons);
  if (!count) return;
  ImDrawList* d = ImGui::GetForegroundDrawList();
  const float s = std::clamp(io.DisplaySize.y / 1080.0f, 0.4f, 4.0f), r = 19 * s, edge = r + 14 * s;
  const bool playstation = ps_buttons::PlayStationPad();
  for (int i = 0; i < count; ++i) {
    const Icon& icon = icons[size_t(i)];
    const char* letter = icon.button == kA ? "A" : icon.button == kB ? "B" : icon.button == kX ? "X" : "Y";
    const ImU32 colour = playstation ? (icon.button == kA   ? IM_COL32(124, 178, 232, 255)
                                        : icon.button == kB ? IM_COL32(255, 102, 102, 255)
                                        : icon.button == kX ? IM_COL32(255, 145, 210, 255)
                                                            : IM_COL32(64, 226, 160, 255))
                                     : (icon.button == kA   ? IM_COL32(110, 200, 70, 255)
                                        : icon.button == kB ? IM_COL32(235, 70, 60, 255)
                                        : icon.button == kX ? IM_COL32(60, 145, 235, 255)
                                                            : IM_COL32(250, 195, 40, 255));
    // Above the head; a teammate out of the picture keeps his button at the edge.
    const ImVec2 c(std::clamp((icon.x + 1) / 2 * io.DisplaySize.x, edge, io.DisplaySize.x - edge),
                   std::clamp((1 - icon.y) / 2 * io.DisplaySize.y - r - 8 * s, edge, io.DisplaySize.y - edge));
    const float size = icon.pressed ? r * 1.15f : r;
    d->AddCircleFilled(ImVec2(c.x, c.y + 2 * s), size + 2 * s, IM_COL32(0, 0, 0, 110));
    d->AddCircleFilled(c, size, icon.pressed ? IM_COL32(250, 250, 250, 245) : IM_COL32(20, 22, 26, 235));
    d->AddCircle(c, size, colour, 0, 2.5f * s);
    if (playstation) {
      Shape(d, icon.button, c, size * 0.55f, 3 * s, colour);
    } else {
      ImFont* font = ChatFont() ? ChatFont() : ImGui::GetFont();
      const float text = size * 1.35f;
      const ImVec2 box = font->CalcTextSizeA(text, FLT_MAX, 0, letter);
      d->AddText(font, text, ImVec2(c.x - box.x / 2, c.y - box.y / 2), colour, letter);
    }
    if (icon.held > 0) {  // towards a saucer pass
      d->PathArcTo(c, size + 5 * s, -1.5708f, -1.5708f + 6.2832f * icon.held);
      d->PathStroke(IM_COL32(255, 255, 255, 240), 0, 3.5f * s);
    }
  }
}

}  // namespace nhl::ui
