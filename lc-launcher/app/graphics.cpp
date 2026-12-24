// The page Graphics: [video] in nhl_settings.ini. Every change is saved at once and counts
// from the next start of the game.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <utility>

#include "../ini.h"
#include "imgui_internal.h"
#include "look.h"
#include "pages.h"
#include "xbox.h"

using namespace look;

namespace {
struct Setting { const char* id; const char* label; const char* key; std::vector<const char*> names, values; };
const Setting kMode = { "g0", "Display mode", "fullscreen", { "Fullscreen", "Windowed" }, { "1", "0" } };
const Setting kScale = { "g1", "Render resolution", "render_scale", { "Native", "4K", "1440p", "1080p", "720p", "480p", "360p" },
                         { "native", "3", "2", "1.5", "1", "0.6667", "0.5" } };
const Setting kQuality[] = { { "g5", "Anti-aliasing", "msaa", { "Off", "2x", "4x", "8x" }, { "0", "2", "4", "8" } },
                             { "g6", "Texture filtering", "aniso", { "Off", "2x", "4x", "8x", "16x" }, { "1", "2", "4", "8", "16" } },
                             { "g7", "Shadows", "shadow_scale", { "Low", "High", "Ultra" }, { "1", "2", "4" } },
                             { "g8", "Lighting and effects", "fx_scale", { "Low", "High", "Ultra" }, { "1", "2", "4" } } };
const std::vector<const char*> kRates = { "30 fps", "60 fps", "120 fps" }, kPresets = { "Low", "Medium", "High", "Ultra" };
constexpr const char* kPreset[][4] = { { "0", "1", "1", "1" }, { "2", "8", "2", "2" }, { "4", "16", "2", "4" }, { "8", "16", "4", "4" } };   // as kQuality

// What counts where the file says nothing. The game's own defaults are the PS3's in part, so
// they are written down before the first start.
constexpr const char* kDefaults[][2] = { { "fullscreen", "1" }, { "render_scale", "native" }, { "hz60", "0" }, { "frame_cap", "0" }, { "frame_skip", "0" },
                                         { "vrr", "1" }, { "msaa", "4" }, { "aniso", "16" }, { "shadow_scale", "2" }, { "fx_scale", "4" },
                                         { "ice_bounce", "1" }, { "no_crowd", "0" } };

// The Xbox 360 build: its own file and names (xbox.h); what the file does not say is the build's default.
// The lists are those of the game's own menu (rinkside, nhl_overlay.cpp), so each shows what the other saved.
const Setting kXMode = { "g0", "Display mode", "display_mode", { "Fullscreen", "Borderless", "Windowed" }, { "2", "1", "0" } };
const Setting kXRate = { "g2", "Frame rate limit", "fps_cap", { "30 / 60 fps", "60 fps", "120 fps", "144 fps", "165 fps", "240 fps", "Unlimited" },
                         { "0", "60", "120", "144", "165", "240", "-1" } };
const Setting kXFilter = { "g6", "Texture filtering", "anisotropic", { "Off", "1x", "2x", "4x", "8x", "16x" }, { "0", "1", "2", "3", "4", "5" } };
const Setting kXCrowd = { "g10", "Crowd", "crowd", { "Full", "Empty seats", "Off" }, { "0", "1", "2" } };
const Setting kXEffect = { "g11", "Scaling filter", "ffx_effect", { "Bilinear", "FSR 1", "CAS" }, { "bilinear", "fsr", "cas" } };
const std::vector<const char*> kXScales = { "720p", "1080p", "1440p", "2160p" }, kXSizes = { "720p", "1080p", "1440p", "2160p" };
constexpr const char* kXSize[][2] = { { "1280", "720" }, { "1920", "1080" }, { "2560", "1440" }, { "3840", "2160" } };
const std::vector<const char*> kXSharp = { "0%", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%" };
const std::vector<const char*> kXMonitors = { "Default", "Monitor 1", "Monitor 2", "Monitor 3", "Monitor 4", "Monitor 5", "Monitor 6", "Monitor 7", "Monitor 8" };
constexpr const char* kXDefaults[][2] = { { "display_mode", "1" }, { "render_1080p", "0" }, { "supersampling", "1" }, { "fps_cap", "-1" }, { "vsync", "1" },
                                          { "anisotropic", "5" }, { "fxaa", "1" }, { "shadow_filter_linear", "1" }, { "crowd", "0" },
                                          { "shadow_softness", "0" }, { "perf_hide", "0" },
                                          { "window_width", "1920" }, { "window_height", "1080" }, { "monitor", "0" }, { "ffx_effect", "bilinear" },
                                          { "ffx_cas_sharpness", "" }, { "ffx_fsr_sharpness", "" } };     // "": not saved yet

// The presets of the game's menu (kGraphicsPresets, nhl_settings.h): the same keys and values.
// Low: empty seats, no ice or glass reflections, flashes or particles, 2x filtering, the console's frame rate.
constexpr const char* kXPresetKeys[] = { "render_1080p", "supersampling", "ffx_effect", "fxaa", "shadow_softness", "anisotropic", "crowd", "perf_hide", "fps_cap" };
constexpr const char* kXPreset[][std::size(kXPresetKeys)] = { { "0", "1", "bilinear", "1", "0", "5", "0", "0", "-1" },
                                                              { "0", "1", "bilinear", "0", "0", "2", "1", "102", "0" } };
const std::vector<const char*> kXPresets = { "Default", "Low" };

// Whether the file's settings are that preset, read as the game reads them.
bool is_preset(std::map<std::string, std::string>& video, int preset)
{
    auto yes = [](const std::string& v) { return v == "1" || v == "true"; };
    for (size_t k = 0; k < std::size(kXPresetKeys); k++) {
        const std::string key = kXPresetKeys[k], now = video[key], want = kXPreset[preset][k];
        if (key == "ffx_effect") { if (now != want) return false; }
        else if (key == "fxaa" || key == "render_1080p") { if (yes(now) != yes(want)) return false; }
        else if (key == "supersampling") { if (atoi(now.c_str()) > 1 && !yes(video["render_1080p"])) return false; }
        else if (atoi(now.c_str()) != atoi(want.c_str())) return false;
    }
    return true;
}

// The sharpness in percent: one value for both filters, in both keys, as the game's menu keeps it
// (nhl_settings.h). FSR's key counts the other way, 2 is the softest. Unsaved: the game's defaults.
int sharpness(const std::string& effect, const std::string& cas, const std::string& fsr)
{
    const double v = effect == "cas" ? atof(cas.c_str()) : 1 - (fsr.empty() ? .2 : atof(fsr.c_str())) / 2;
    return (int)std::lround(std::min(1., std::max(0., v)) * 100);
}

// Which of the values it is; -1: one that was written by hand.
int index_of(const Setting& s, const std::string& v)
{
    for (size_t i = 0; i < s.values.size(); i++)
        if (v == s.values[i] || (atof(v.c_str()) != 0 && atof(v.c_str()) == atof(s.values[i]))) return (int)i;
    return -1;
}
}  // namespace

void App::load_video()
{
    video.clear();
    xbox_game = xbox::installed(dir);
    if (xbox_game) {
        const auto now = xbox::settings(dir);
        for (const auto& [key, value] : kXDefaults) video[key] = now.count(key) ? now.at(key) : value;
        if (!now.count("display_mode") && now.count("fullscreen")) video["display_mode"] = now.at("fullscreen") == "0" ? "0" : "1";   // a file from before there were three
        return;
    }
    const std::wstring f = (dir / "nhl_settings.ini").wstring();
    Ini ini;
    const bool there = ini.load(f);
    bool missing = false;
    for (const auto& [key, value] : kDefaults) {
        video[key] = ini.get("video", key);
        if (!video[key].empty()) continue;
        ini.set("video", key, video[key] = value);
        missing = true;
    }
    if (there && missing) ini.save(f, kIniHead);
}

void App::set_video(const std::vector<std::pair<const char*, const char*>>& values)
{
    if (xbox_game) {
        std::vector<std::pair<std::string, std::string>> v;
        for (const auto& [key, value] : values) v.push_back({ key, video[key] = value });
        xbox::set(dir, v);
        return;
    }
    const std::wstring f = (dir / "nhl_settings.ini").wstring();
    Ini ini;
    const bool there = ini.load(f);
    for (const auto& [key, value] : values) ini.set("video", key, video[key] = value);
    if (there) ini.save(f, kIniHead);
}

void App::draw_graphics(ImVec2 o, ImVec2 size)
{
    if (std::exchange(enter, false)) jump("g0");
    ImGui::SetCursorScreenPos(o);
    ImGui::BeginChild("graphics", size, ImGuiChildFlags_NavFlattened);      // scrolls when the window is small
    const ImVec2 at = ImGui::GetCursorScreenPos() + ImVec2(40 * S, 28 * S);
    const float room = size.x - 80 * S, gap = 16 * S, rh = 50 * S, pad = 16 * S;
    const bool two = room >= 600 * S;
    const float w = std::min(two ? std::floor((room - gap) / 2) : room, 520 * S);
    text(at, "Graphics", 26, C.text, Font::Bold);

    ImVec2 p;
    int row = 0, column = -1;
    auto card = [&](ImVec2 a, const char* title, int rows) {
        text(a, title, 14, C.text, Font::Bold);
        p = a + ImVec2(0, 28 * S);
        panel(p, p + ImVec2(w, rows * rh));
        row = 0;
        column = two ? column + 1 : 0;
    };
    auto next = [&](const char* label) {        // returns the row's right edge, half way down
        if (row++) {
            ImGui::GetWindowDrawList()->AddLine(p + ImVec2(pad, 0), p + ImVec2(w - pad, 0), C.line, S);
        }
        text(p + ImVec2(pad, (rh - measure(label, 14).y) / 2), label, 14, C.text);
        const ImVec2 r = p + ImVec2(w - pad, rh / 2);
        p.y += rh;
        return r;
    };
    const ImVec2 box(116 * S, 32 * S);
    auto pick = [&](const char* id, const char* label, const std::string& now, const std::vector<const char*>& names, int chosen) {
        const int n = dropdown(id, next(label) - ImVec2(box.x, box.y / 2), box, now, names, chosen);
        place(id, column);
        return n;
    };
    auto setting = [&](const Setting& s) {
        const int i = index_of(s, video[s.key]);
        if (const int n = pick(s.id, s.label, i < 0 ? video[s.key] : s.names[i], s.names, i); n >= 0) set_video({ { s.key, s.values[n] } });
    };
    auto on_off = [&](const char* id, const char* label, const char* key, const char* on, const char* off) {
        bool v = on[0] == '0' ? video[key] == on : video[key] != off;
        if (toggle(id, next(label) - ImVec2(box.x, box.y / 2), box, &v)) set_video({ { key, v ? on : off } });
        place(id, column);
    };

    columns_begin();
    const ImVec2 left = at + ImVec2(0, 48 * S);
    if (xbox_game) {
        int displays = 0;
        SDL_free(SDL_GetDisplays(&displays));
        const bool windowed = video["display_mode"] == "0", monitors = displays > 1 || video["monitor"] != "0", sharpens = video["ffx_effect"] != "bilinear";
        card(left, "Display", 4 + windowed + monitors);
        const int mode = index_of(kXMode, video["display_mode"]);
        if (const int n = pick(kXMode.id, kXMode.label, mode < 0 ? video["display_mode"] : kXMode.names[mode], kXMode.names, mode); n == 2)
            set_video({ { "display_mode", "0" }, { "fullscreen", "0" } });
        else if (n >= 0)
            set_video({ { "display_mode", kXMode.values[n] }, { "fullscreen", "1" }, { "fullscreen_kind", kXMode.values[n] } });    // the last: where F11 goes
        if (windowed) {
            int size_now = -1;
            for (int i = 0; i < (int)std::size(kXSize); i++) if (video["window_width"] == kXSize[i][0] && video["window_height"] == kXSize[i][1]) size_now = i;
            if (const int n = pick("g12", "Window size", size_now < 0 ? video["window_width"] + " x " + video["window_height"] : kXSizes[size_now], kXSizes, size_now); n >= 0)
                set_video({ { "window_width", kXSize[n][0] }, { "window_height", kXSize[n][1] } });
        }
        if (monitors) {
            const std::vector<const char*> names(kXMonitors.begin(), kXMonitors.begin() + std::clamp(displays + 1, 1, (int)kXMonitors.size()));
            const int monitor = atoi(video["monitor"].c_str()), known = monitor >= 0 && monitor < (int)names.size() ? monitor : -1;
            if (const int n = pick("g13", "Monitor", known < 0 ? "Monitor " + video["monitor"] : names[known], names, known); n >= 0)
                set_video({ { "monitor", std::to_string(n).c_str() } });
        }
        // 1080p has a key of its own, which wins; the others are multiples of 720p.
        const int multiple = atoi(video["supersampling"].c_str());
        const int scale = video["render_1080p"] == "1" || video["render_1080p"] == "true" ? 1 : multiple == 2 || multiple == 3 ? multiple : 0;
        if (const int n = pick("g1", "Render resolution", kXScales[scale], kXScales, scale); n >= 0)
            set_video({ { "render_1080p", n == 1 ? "1" : "0" }, { "supersampling", n == 3 ? "3" : n == 2 ? "2" : "1" } });
        setting(kXRate);
        on_off("g3", "VSync", "vsync", "1", "0");
        card(two ? left + ImVec2(w + gap, 0) : ImVec2(left.x, p.y + 24 * S), "Quality", 6 + sharpens);
        const int preset = is_preset(video, 0) ? 0 : is_preset(video, 1) ? 1 : -1;
        if (const int n = pick("g4", "Preset", preset < 0 ? "Custom" : kXPresets[preset], kXPresets, preset); n >= 0) {
            std::vector<std::pair<const char*, const char*>> values;
            for (size_t k = 0; k < std::size(kXPresetKeys); k++) values.push_back({ kXPresetKeys[k], kXPreset[n][k] });
            set_video(values);
        }
        on_off("g5", "Anti-aliasing", "fxaa", "1", "0");
        setting(kXFilter);
        on_off("g7", "Soft shadows", "shadow_filter_linear", "1", "0");
        setting(kXCrowd);
        // Both keys at once, written as the game writes them.
        auto set_sharpness = [&](int percent) {
            const std::string cas = std::to_string(percent / 100.), fsr = std::to_string((100 - percent) / 50.);
            set_video({ { "ffx_cas_sharpness", cas.c_str() }, { "ffx_fsr_sharpness", fsr.c_str() } });
        };
        const std::string effect = video["ffx_effect"];
        setting(kXEffect);
        if (video["ffx_effect"] != effect && video["ffx_effect"] != "bilinear" && (video["ffx_cas_sharpness"].empty() || video["ffx_fsr_sharpness"].empty())) set_sharpness(50);
        if (sharpens) {
            const int percent = sharpness(video["ffx_effect"], video["ffx_cas_sharpness"], video["ffx_fsr_sharpness"]);
            if (const int n = pick("g14", "Sharpness", std::to_string(percent) + "%", kXSharp, percent % 10 ? -1 : percent / 10); n >= 0) set_sharpness(n * 10);
        }
        columns_end();
        ImGui::SetCursorScreenPos(ImVec2(at.x, std::max(p.y, left.y) + 28 * S));
        ImGui::Dummy(ImVec2(1, 1));
        ImGui::EndChild();
        return;
    }
    card(left, "Display", 4);
    setting(kMode);
    setting(kScale);
    const int rate = video["frame_cap"] == "30" ? 0 : video["hz60"] == "1" ? 2 : 1;
    // At 30 fps, frames that would show the same game state again are left out as well.
    if (const int n = pick("g2", "Frame rate limit", kRates[rate], kRates, rate); n >= 0)
        set_video({ { "frame_cap", n == 0 ? "30" : "0" }, { "hz60", n == 2 ? "1" : "0" }, { "frame_skip", n == 0 ? "1" : "0" } });
    on_off("g3", "Variable refresh rate", "vrr", "1", "0");

    card(two ? left + ImVec2(w + gap, 0) : ImVec2(left.x, p.y + 24 * S), "Quality", 7);
    int preset = -1;
    for (int i = 0; i < (int)std::size(kPreset); i++) {
        bool same = true;
        for (size_t k = 0; k < std::size(kQuality); k++) same &= index_of(kQuality[k], video[kQuality[k].key]) == index_of(kQuality[k], kPreset[i][k]);
        if (same) preset = i;
    }
    if (const int n = pick("g4", "Preset", preset < 0 ? "Custom" : kPresets[preset], kPresets, preset); n >= 0)
        set_video({ { "msaa", kPreset[n][0] }, { "aniso", kPreset[n][1] }, { "shadow_scale", kPreset[n][2] }, { "fx_scale", kPreset[n][3] } });
    for (const Setting& s : kQuality) setting(s);
    on_off("g9", "Ice lighting", "ice_bounce", "1", "0");
    on_off("g10", "Crowd", "no_crowd", "0", "2");

    columns_end();

    ImGui::SetCursorScreenPos(ImVec2(at.x, std::max(p.y, left.y) + 28 * S));
    ImGui::Dummy(ImVec2(1, 1));
    ImGui::EndChild();
}
