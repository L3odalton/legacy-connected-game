// The cards of the pages Settings, Help and Sound: a title, a box and rows with a line between them.
#pragma once
#include <string>

#include "imgui_internal.h"
#include "look.h"

struct Cards {
    static constexpr float kRow = 50, kPad = 16;
    float w;
    ImVec2 p{};
    int row = 0;
    void open(ImVec2 at, const char* title, float height)
    {
        using namespace look;
        text(at, title, 14, C.text, Font::Bold);
        p = at + ImVec2(0, 28 * S);
        panel(p, p + ImVec2(w, height));
        row = 0;
    }
    // Returns the row's right edge, half way down. more: a second line, in a small font.
    ImVec2 next(const std::string& label, const std::string& more = {}, float right = 0)
    {
        using namespace look;
        const float rh = kRow * S, pad = kPad * S;
        if (row++) ImGui::GetWindowDrawList()->AddLine(p + ImVec2(pad, 0), p + ImVec2(w - pad, 0), C.line, S);
        if (more.empty()) text(p + ImVec2(pad, (rh - measure(label, 14).y) / 2), label, 14, C.text);
        else {
            text(p + ImVec2(pad, 6 * S), label, 14, C.text);
            text(p + ImVec2(pad, 27 * S), more.find('\\') != std::string::npos ? shorten(more, 12, w - 2 * pad - right) : cut(more, 12, w - 2 * pad - right), 12, C.dim);
        }
        const ImVec2 r = p + ImVec2(w - pad, rh / 2);
        p.y += rh;
        return r;
    }
};
