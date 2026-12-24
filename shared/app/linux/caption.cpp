// The text of a broadcast wipe (shared/media/broadcast_caption.h), which Windows draws with GDI.

#include "shared/app/linux/caption.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <windows.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <imstb_truetype.h>

namespace rinkside::wipe {
namespace {

struct Font {
  stbtt_fontinfo info{};
  bool ok = false;
  explicit Font(int resource) {
    const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
    const auto* data = static_cast<const unsigned char*>(LockResource(LoadResource(nullptr, found)));
    ok = data && stbtt_InitFont(&info, data, stbtt_GetFontOffsetForIndex(data, 0));
  }
};

float Width(const Font& font, const std::wstring& text, float scale) {
  int units = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    int advance = 0;
    stbtt_GetCodepointHMetrics(&font.info, int(text[i]), &advance, nullptr);
    units += advance;
    if (i + 1 < text.size()) units += stbtt_GetCodepointKernAdvance(&font.info, int(text[i]), int(text[i + 1]));
  }
  return float(units) * scale;
}

// One line centred on (440, center) of the 880 x 224 canvas, as large as fits.
bool Draw(Caption& out, const Font& font, std::wstring text, bool primary, int center) {
  if (!font.ok) return false;
  const float sx = float(out.width) / 880, sy = float(out.height) / 224;
  const float shade = primary ? 1.f : 205.f / 255;
  int size = primary ? 108 : 40;
  float em = 0;
  for (;; size -= 4) {
    em = stbtt_ScaleForMappingEmToPixels(&font.info, float(size));
    if (Width(font, text, em) <= 872 || size == 28) break;
  }
  if (Width(font, text, em) > 872) {
    while (!text.empty() && Width(font, text + L"\u2026", em) > 872) text.pop_back();
    text += L'\u2026';
  }
  int ascent = 0, descent = 0, gap = 0;
  stbtt_GetFontVMetrics(&font.info, &ascent, &descent, &gap);
  float x = 440 - Width(font, text, em) / 2;
  const float baseline = float(center) + float(ascent + descent) * em / 2;
  std::vector<unsigned char> glyph;
  for (size_t i = 0; i < text.size(); ++i) {
    const float px = x * sx, py = baseline * sy;
    const float fx = px - std::floor(px), fy = py - std::floor(py);
    int x0, y0, x1, y1;
    stbtt_GetCodepointBitmapBoxSubpixel(&font.info, int(text[i]), em * sx, em * sy, fx, fy, &x0, &y0, &x1, &y1);
    const int w = x1 - x0, h = y1 - y0;
    if (w > 0 && h > 0) {
      glyph.assign(size_t(w) * h, 0);
      stbtt_MakeCodepointBitmapSubpixel(&font.info, glyph.data(), w, h, w, em * sx, em * sy, fx, fy, int(text[i]));
      for (int gy = 0; gy < h; ++gy)
        for (int gx = 0; gx < w; ++gx) {
          const int tx = int(std::floor(px)) + x0 + gx, ty = int(std::floor(py)) + y0 + gy;
          if (tx < 0 || ty < 0 || tx >= out.width || ty >= out.height) continue;
          auto& a = out.alpha[size_t(ty) * out.width + tx];
          a = std::max(a, uint8_t(float(glyph[size_t(gy) * w + gx]) * shade + 0.5f));
        }
    }
    int advance = 0;
    stbtt_GetCodepointHMetrics(&font.info, int(text[i]), &advance, nullptr);
    if (i + 1 < text.size()) advance += stbtt_GetCodepointKernAdvance(&font.info, int(text[i]), int(text[i + 1]));
    x += float(advance) * em;
  }
  return true;
}

}  // namespace

bool DrawCaption(Caption& out, const std::wstring& title, const std::wstring& detail) {
  static const Font condensed(10218), plain(10213);
  const bool ok = Draw(out, condensed, title, true, detail.empty() ? 112 : 81);
  if (!detail.empty()) Draw(out, plain, detail, false, 167);
  return ok;
}

}  // namespace rinkside::wipe
