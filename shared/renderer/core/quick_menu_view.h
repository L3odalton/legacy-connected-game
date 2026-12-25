// How the menu, the invite card and the friend picker look (nhl_quick_menu.inc fills them): plain data
// in, draw calls and mouse hits out. Needs ImGui's draw list and nothing of the game.
//
// Sizes are for a 1080-line screen seen from a sofa (text 28) and grow with the screen; `q` is pixels per
// unit. The colours are the launcher's.

#pragma once

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace nhl::ui::quick {

namespace color {
constexpr ImU32 kBar = IM_COL32(0x0A, 0x0A, 0x0A, 255), kPage = IM_COL32(0x1F, 0x1F, 0x1F, 255),
                kCard = IM_COL32(0x29, 0x29, 0x29, 255), kLine = IM_COL32(0x45, 0x45, 0x45, 255),
                kFocus = IM_COL32(0x11, 0x5E, 0xA3, 255), kAccent = IM_COL32(0x47, 0x9E, 0xF5, 255),
                kHeading = IM_COL32(0x9F, 0xC9, 0xF5, 255), kText = IM_COL32_WHITE,
                kDim = IM_COL32(0xC2, 0xC2, 0xC2, 255), kFaint = IM_COL32(0x8A, 0x8A, 0x8A, 255),
                kGood = IM_COL32(0x54, 0xB0, 0x54, 255), kShade = IM_COL32(0, 0, 0, 150);
}

constexpr float kText = 28, kSmall = 24, kTitle = 34;

struct Fonts {
  // Baked at a small and a large size: the backend builds the atlas once, so a glyph is scaled to its size.
  ImFont *small_regular = nullptr, *small_bold = nullptr, *large_regular = nullptr, *large_bold = nullptr;
};

struct Canvas {
  ImDrawList* d = nullptr;
  ImVec2 screen;
  float q = 1;
  Fonts fonts;
  // Draws the game's picture of a button ("a", "lb", ...) `size` high, centred; false until it is loaded.
  std::function<bool(ImDrawList*, const char* icon, ImVec2 center, float size)> picture;
  bool keyboard = false;     // the legends show keys, not buttons
  bool playstation = false;  // no Xbox letters while a picture loads
  bool mouse = false;        // the pointer is over the game's window and moved or clicked

  float U(float v) const { return std::round(v * q); }
  ImFont* Font(float size, bool bold) const {
    const bool little = size * q <= 23.0f;
    ImFont* f = bold ? (little ? fonts.small_bold : fonts.large_bold)
                     : (little ? fonts.small_regular : fonts.large_regular);
    return f ? f : ImGui::GetFont();
  }
  float Width(const std::string& s, float size, bool bold = false) const {
    return Font(size, bold)->CalcTextSizeA(size * q, FLT_MAX, 0, s.c_str()).x;
  }
  // `y` is the line's middle; right: `x` is its right end. Cut with "..." to `limit` pixels.
  float Text(float x, float y, float size, ImU32 ink, std::string s, bool bold = false, float limit = 0,
             bool right = false) const {
    float w = Width(s, size, bold);
    if (limit > 0 && w > limit) {
      while (!s.empty() && Width(s + "...", size, bold) > limit) {
        while (!s.empty() && (uint8_t(s.back()) & 0xC0) == 0x80) s.pop_back();  // a whole UTF-8 character
        if (!s.empty()) s.pop_back();
      }
      s += "...";
      w = Width(s, size, bold);
    }
    d->AddText(Font(size, bold), size * q, {std::round(right ? x - w : x), std::round(y - size * q * 0.5f)}, ink,
               s.c_str());
    return w;
  }
  void Box(float x, float y, float w, float h, ImU32 fill, float radius = 0) const {
    d->AddRectFilled({x, y}, {x + w, y + h}, fill, U(radius));
  }
  bool Over(float x, float y, float w, float h) const {
    return mouse && ImGui::IsMouseHoveringRect({x, y}, {x + w, y + h}, false);
  }
  bool Clicked(float x, float y, float w, float h) const {
    return Over(x, y, w, h) && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }
};

// What a button does; a click on its legend does it too.
enum Action { kNone, kAccept, kDecline, kLater, kBack, kQuit, kChange, kPageLeft, kPageRight };

struct Legend {
  Action action;
  const char* icon;  // the game's name for the button's picture
  const char* key;
  const char* label;
};

// A button or key at `x`, its middle at `y`; returns its width.
inline float DrawButton(const Canvas& c, float x, float y, const char* icon, const char* key) {
  const float size = c.U(40);
  if (c.keyboard) {
    const float w = std::max(size, c.Width(key, 22, true) + c.U(22)), h = c.U(38);
    c.d->AddRect({x, y - h / 2}, {x + w, y + h / 2}, color::kDim, c.U(6), 0, std::max(1.0f, c.q * 1.5f));
    c.Text(x + (w - c.Width(key, 22, true)) / 2, y, 22, color::kText, key, true);
    return w;
  }
  if (icon[1] == 'b') {  // the shoulder buttons: the game's art is dark, for its light menus
    const std::string name = std::string(icon[0] == 'l' ? "L" : "R") + (c.playstation ? "1" : "B");
    const float w = c.U(54), h = c.U(36);
    c.Box(x, y - h / 2, w, h, color::kDim, 9);
    c.Text(x + (w - c.Width(name, 22, true)) / 2, y, 22, color::kBar, name, true);
    return w;
  }
  const ImVec2 center(x + size / 2, y);
  if (c.picture && c.picture(c.d, icon, center, size)) return size;
  const char letter = icon[0];
  const ImU32 disc = letter == 'a' ? IM_COL32(0x5B, 0x9C, 0x2C, 255) : letter == 'b' ? IM_COL32(0xC3, 0x33, 0x1F, 255)
                   : letter == 'x' ? IM_COL32(0x2F, 0x63, 0xC0, 255) : letter == 'y' ? IM_COL32(0xC9, 0x9A, 0x10, 255)
                                                                     : color::kLine;
  c.d->AddCircleFilled(center, size * 0.46f, c.playstation ? color::kLine : disc, 32);
  if (!c.playstation) {
    const std::string s(1, char(std::toupper(uint8_t(letter))));
    c.Text(center.x - c.Width(s, 24, true) / 2, y, 24, color::kText, s, true);
  }
  return size;
}

// The legends in a row from `x`; the action whose legend was clicked.
inline Action DrawLegends(const Canvas& c, float x, float y, const std::vector<Legend>& items, float size = 26) {
  Action hit = kNone;
  for (const Legend& item : items) {
    const float x0 = x;
    x += DrawButton(c, x, y, item.icon, item.key) + c.U(12);
    x += c.Width(item.label, size);
    if (c.Over(x0 - c.U(10), y - c.U(28), x - x0 + c.U(20), c.U(56)))
      c.Box(x0 - c.U(10), y - c.U(28), x - x0 + c.U(20), c.U(56), IM_COL32(255, 255, 255, 28), 6);
    if (c.Clicked(x0 - c.U(10), y - c.U(28), x - x0 + c.U(20), c.U(56))) hit = item.action;
    c.Text(x - c.Width(item.label, size), y, size, color::kText, item.label);
    x += c.U(38);
  }
  return hit;
}

// --- The invite card ----------------------------------------------------------------------------------

struct Card {
  std::string kind, name, league;
  std::vector<Legend> legends;
};

inline Action DrawCard(const Canvas& c, const Card& card) {
  const float w = std::min(c.U(640), c.screen.x - c.U(80)), pad = c.U(32);
  const float body = card.league.empty() ? c.U(132) : c.U(172), foot = c.U(80);
  const float x = c.screen.x - w - c.U(48), y = c.U(48), bar = c.U(8), inner = w - pad * 2 - bar;
  c.Box(x - c.U(6), y - c.U(4), w + c.U(12), body + foot + c.U(14), IM_COL32(0, 0, 0, 90), 14);
  c.Box(x, y, w, body + foot, color::kCard, 10);
  c.d->AddRectFilled({x, y + body}, {x + w, y + body + foot}, color::kPage, c.U(10), ImDrawFlags_RoundCornersBottom);
  c.d->AddRectFilled({x, y}, {x + bar, y + body}, color::kAccent, c.U(10), ImDrawFlags_RoundCornersTopLeft);
  c.d->AddRect({x, y}, {x + w, y + body + foot}, color::kLine, c.U(10), 0, std::max(1.0f, c.q));
  const float tx = x + bar + pad;
  c.Text(tx, y + c.U(38), kSmall, color::kHeading, card.kind, true, inner);
  c.Text(tx, y + c.U(88), 42, color::kText, card.name, true, inner);
  if (!card.league.empty()) c.Text(tx, y + c.U(138), kSmall, color::kDim, card.league, false, inner);
  return DrawLegends(c, tx, y + body + foot / 2, card.legends);
}

// --- The panel: the menu's pages and the friend picker ------------------------------------------------

struct Row {
  enum Type { kSection, kPerson, kChoice, kLevel, kEmpty } type = kPerson;
  std::string label, value;
  int level = 0, max = 10;        // kLevel
  ImU32 value_ink = color::kDim;
  ImU32 dot = 0;                  // kPerson: the dot before the name, 0 none
  bool dim = false;               // kPerson: not to be chosen for anything
  bool Focusable() const { return type == kPerson || type == kChoice || type == kLevel; }
};

struct Panel {
  std::string title;               // instead of tabs
  std::vector<std::string> tabs;
  int tab = 0;
  int badge = 0;                   // a count on the first tab
  std::vector<Row> rows;
  std::vector<Legend> legends;
  bool ask_quit = false;
  int quit_choice = 1;             // 0 Quit, 1 Cancel
  float width = 1100, height = 900;
};

struct PanelState {
  float scroll = 0;
};

struct Hit {
  int tab = -1, over = -1, row = -1;  // over: the row the moving pointer is on; row: the one clicked
  int dir = 0;                        // the click's side of a setting: -1 the left chevron, 1 the rest
  int quit = -1;                      // the button of the question
  Action action = kNone;
};

inline void DrawChevron(const Canvas& c, float x, float y, int dir, ImU32 ink) {
  const float r = c.U(8);
  const ImVec2 points[] = {{x - dir * r / 2, y - r}, {x + dir * r / 2, y}, {x - dir * r / 2, y + r}};
  c.d->AddPolyline(points, 3, ink, 0, std::max(2.0f, c.q * 3));
}

inline Hit DrawPanel(const Canvas& c, const Panel& p, PanelState& state, int focus, float dt) {
  Hit hit;
  const bool live = !p.ask_quit;  // under the question nothing else is clicked
  c.d->AddRectFilled({0, 0}, c.screen, color::kShade);
  const float head = c.U(88), foot = c.U(84), pad = c.U(36), row_h = c.U(60), section_h = c.U(62);
  const float w = std::min(c.U(p.width), c.screen.x - c.U(64));
  float content = c.U(12) * 2;
  for (const Row& r : p.rows) content += r.type == Row::kSection ? section_h : row_h;
  const float h = std::min({c.U(p.height), c.screen.y - c.U(64), std::max(content, c.U(260)) + head + foot});
  // The menu keeps its size from page to page; a list on its own is as high as it needs.
  const float full = p.tabs.empty() ? h : std::min(c.U(p.height), c.screen.y - c.U(64));
  const float x = std::round((c.screen.x - w) / 2), y = std::round((c.screen.y - full) / 2);
  c.Box(x, y, w, full, color::kPage, 10);
  c.d->AddRectFilled({x, y}, {x + w, y + head}, color::kBar, c.U(10), ImDrawFlags_RoundCornersTop);
  c.d->AddRectFilled({x, y + full - foot}, {x + w, y + full}, color::kCard, c.U(10), ImDrawFlags_RoundCornersBottom);

  // The title, or the pages with their shoulder buttons.
  const float head_y = y + head / 2;
  if (p.tabs.empty()) {
    c.Text(x + pad, head_y, kTitle, color::kText, p.title, true, w - pad * 2);
  } else {
    float tx = x + pad;
    const auto shoulder = [&](const char* icon, const char* key, Action action) {
      const float bw = DrawButton(c, tx, head_y, icon, key);
      if (live && c.Clicked(tx, y, bw, head)) hit.action = action;
      tx += bw + c.U(24);
    };
    shoulder("lb", "PgUp", kPageLeft);
    for (int i = 0; i < int(p.tabs.size()); ++i) {
      const bool on = i == p.tab;
      const float text = c.Width(p.tabs[i], 30, true);
      const bool badge = i == 0 && p.badge > 0;
      const float tw = text + (badge ? c.U(46) : 0) + c.U(40);
      if (live && c.Clicked(tx, y, tw, head)) hit.tab = i;
      c.Text(tx + c.U(20), head_y, 30, on || c.Over(tx, y, tw, head) ? color::kText : color::kFaint, p.tabs[i], true);
      if (badge) {
        const ImVec2 at(tx + c.U(20) + text + c.U(28), head_y);
        c.d->AddCircleFilled(at, c.U(16), color::kFocus, 28);
        const std::string n = std::to_string(p.badge);
        c.Text(at.x - c.Width(n, 20, true) / 2, at.y, 20, color::kText, n, true);
      }
      if (on) c.Box(tx + c.U(14), y + head - c.U(5), tw - c.U(28), c.U(5), color::kAccent);
      tx += tw + c.U(4);
    }
    tx += c.U(20);
    shoulder("rb", "PgDn", kPageRight);
  }

  // The rows, scrolled so the chosen one shows; at the first, its heading shows too.
  const float top = y + head, view = full - head - foot;
  float at = c.U(12), focus_top = 0, focus_bottom = 0;
  int first = -1;
  for (int i = 0; i < int(p.rows.size()); ++i) {
    const float rh = p.rows[i].type == Row::kSection ? section_h : row_h;
    if (first < 0 && p.rows[i].Focusable()) first = i;
    if (i == focus) focus_top = i == first ? 0 : at, focus_bottom = at + rh;
    at += rh;
  }
  const float most = std::max(0.0f, content - view);
  float to = state.scroll;
  if (focus_top - c.U(70) < to) to = focus_top - c.U(70);
  if (focus_bottom + c.U(70) > to + view) to = focus_bottom + c.U(70) - view;
  to = std::clamp(to, 0.0f, most);
  state.scroll += (to - state.scroll) * std::min(1.0f, dt * 18);
  if (std::abs(state.scroll - to) < 1) state.scroll = to;
  c.d->PushClipRect({x, top}, {x + w, top + view}, true);
  float ry = top + c.U(12) - std::round(state.scroll);
  const float right = x + w - pad - (most > 0 ? c.U(18) : 0);
  for (int i = 0; i < int(p.rows.size()); ++i) {
    const Row& r = p.rows[i];
    const float rh = r.type == Row::kSection ? section_h : row_h, mid = ry + rh / 2;
    if (ry + rh > top && ry < top + view) {
      const bool on = i == focus;
      const float bx = x + pad - c.U(16), bw = right - bx + c.U(16);
      if (r.type == Row::kSection) {
        c.Text(x + pad, mid + c.U(6), kSmall, color::kHeading, r.label, true);
      } else if (r.type == Row::kEmpty) {
        c.Text(x + pad, mid, kText, color::kFaint, r.label);
      } else {
        const bool over = live && ImGui::IsMouseHoveringRect({x, top}, {x + w, top + view}, false) &&
                          c.Over(bx, ry, bw, rh);
        if (over) hit.over = i;
        if (on) {
          c.Box(bx, ry + c.U(2), bw, rh - c.U(4), color::kFocus, 6);
          c.d->AddRect({bx, ry + c.U(2)}, {bx + bw, ry + rh - c.U(2)}, color::kText, c.U(6), 0,
                       std::max(1.5f, c.q * 2.5f));
        }
        const ImU32 quiet = on ? IM_COL32(0xE6, 0xF0, 0xFA, 255) : r.value_ink;
        const float control = c.U(400), control_x = right - control;
        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
          hit.row = i;
          hit.dir = ImGui::GetIO().MousePos.x >= control_x && ImGui::GetIO().MousePos.x < control_x + control / 2 ? -1 : 1;
        }
        if (r.type == Row::kPerson) {
          float tx = x + pad;
          if (r.dot) {
            c.d->AddCircleFilled({tx + c.U(8), mid}, c.U(7), r.dot, 20);
            tx += c.U(30);
          }
          const float vw = c.Width(r.value, 26);
          const float limit = right - tx;
          c.Text(right, mid, 26, quiet, r.value, false, limit * 0.62f, true);
          c.Text(tx, mid, kText, r.dim && !on ? color::kFaint : color::kText, r.label, true,
                 limit - std::min(vw, limit * 0.62f) - c.U(24));
        } else {
          c.Text(x + pad, mid, kText, color::kText, r.label, false, control_x - x - pad - c.U(16));
          if (r.type == Row::kLevel) {
            const std::string n = std::to_string(r.level);
            const float bar = control - c.U(120), step = bar / float(r.max);
            for (int k = 0; k < r.max; ++k)
              c.Box(control_x + c.U(30) + step * float(k), mid - c.U(9), step - c.U(4), c.U(18),
                    k < r.level ? (on ? color::kText : color::kAccent) : IM_COL32(255, 255, 255, 40), 2);
            c.Text(right - c.U(30), mid, kText, color::kText, n, true, 0, true);
          } else {
            c.Text(control_x + (control - std::min(c.Width(r.value, kText, on), control - c.U(80))) / 2, mid, kText,
                   on ? color::kText : color::kDim, r.value, on, control - c.U(80));
          }
          if (on) {
            DrawChevron(c, control_x + c.U(12), mid, -1, color::kText);
            DrawChevron(c, right - c.U(12), mid, 1, color::kText);
          }
        }
      }
    }
    ry += rh;
  }
  c.d->PopClipRect();
  if (most > 0) {
    const float bar = view - c.U(24), thumb = std::max(c.U(40), bar * view / content);
    const float bx = x + w - c.U(22), by = top + c.U(12) + (bar - thumb) * state.scroll / most;
    c.Box(bx, top + c.U(12), c.U(6), bar, IM_COL32(255, 255, 255, 26), 3);
    c.Box(bx, by, c.U(6), thumb, color::kFaint, 3);
  }

  const float foot_y = y + full - foot / 2;
  const Canvas quiet = [&] {
    Canvas k = c;
    k.mouse = c.mouse && live;
    return k;
  }();
  if (const Action a = DrawLegends(quiet, x + pad, foot_y, p.legends); a != kNone) hit.action = a;
  c.d->AddRect({x, y}, {x + w, y + full}, color::kLine, c.U(10), 0, std::max(1.0f, c.q));

  if (p.ask_quit) {
    c.d->AddRectFilled({x, y}, {x + w, y + full}, color::kShade, c.U(10));
    const float bw = std::min(c.U(620), w - c.U(40)), bh = c.U(220);
    const float bx = std::round((c.screen.x - bw) / 2), by = std::round((c.screen.y - bh) / 2);
    c.Box(bx, by, bw, bh, color::kCard, 10);
    c.d->AddRect({bx, by}, {bx + bw, by + bh}, color::kLine, c.U(10), 0, std::max(1.0f, c.q));
    c.Text(bx + (bw - c.Width("Quit game?", kTitle, true)) / 2, by + c.U(60), kTitle, color::kText, "Quit game?", true);
    static const char* const kNames[] = {"Quit", "Cancel"};
    const float cw = (bw - c.U(36) * 2 - c.U(20)) / 2, ch = c.U(68), cy = by + bh - ch - c.U(32);
    for (int i = 0; i < 2; ++i) {
      const float cx = bx + c.U(36) + float(i) * (cw + c.U(20));
      const bool on = p.quit_choice == i;
      c.Box(cx, cy, cw, ch, on ? color::kFocus : color::kLine, 6);
      if (on) c.d->AddRect({cx, cy}, {cx + cw, cy + ch}, color::kText, c.U(6), 0, std::max(1.5f, c.q * 2.5f));
      c.Text(cx + (cw - c.Width(kNames[i], kText, true)) / 2, cy + ch / 2, kText, color::kText, kNames[i], true);
      if (c.Clicked(cx, cy, cw, ch)) hit.quit = i;
    }
  }
  return hit;
}

}  // namespace nhl::ui::quick
