// The page Graphics: [video] in nhl_settings.ini. Every change is saved at once and counts
// from the next start of the game.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <string_view>
#include <utility>

#include "../ini.h"
#include "imgui_internal.h"
#include "look.h"
#include "pages.h"
#include "plat.h"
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
// Labels, values and order are those of the game's own menu (rinkside, nhl_overlay.cpp), so each shows what the other saved.
const Setting kXMode = { "g0", "Display", "display_mode", { "Windowed", "Borderless", "Fullscreen" }, { "0", "1", "2" } };
const Setting kXFilter = { "g6", "Texture filtering", "anisotropic", { "Off", "1x", "2x", "4x", "8x", "16x" }, { "0", "1", "2", "3", "4", "5" } };
const Setting kXPlayers[] = { { "g25", "Player models", "player_models", { "Original", "Simple", "Detailed" }, { "0", "1", "2" } },
                              { "g26", "Player ambient occlusion", "player_ssao", { "Original", "Off", "On" }, { "0", "1", "2" } },
                              { "g27", "Player self shadows", "player_self_shadows", { "Original", "Off", "On" }, { "0", "1", "2" } } };
const Setting kXCorner = { "g30", "Position", "hud_corner", { "Top left", "Top right", "Bottom left", "Bottom right" }, { "0", "1", "2", "3" } };
const Setting kXCrowd = { "g10", "Crowd", "crowd", { "Full", "Empty seats", "Off" }, { "0", "1", "2" } };
const Setting kXEffect = { "g11", "Scaling filter", "ffx_effect", { "Bilinear", "FSR 1", "CAS" }, { "bilinear", "fsr", "cas" } };
const std::vector<const char*> kXScales = { "720p", "1080p", "1440p", "2160p" }, kXSizes = { "720p", "1080p", "1440p", "2160p" }, kXAa = { "Off", "SMAA" };
constexpr const char* kXSize[][2] = { { "1280", "720" }, { "1920", "1080" }, { "2560", "1440" }, { "3840", "2160" } };
const std::vector<const char*> kXScene = { "100 %", "85 %", "75 %", "67 %", "50 %" };
constexpr int kXScenes[] = { 100, 85, 75, 67, 50 };
const std::vector<const char*> kXSharp = { "0%", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%" };
const std::vector<const char*> kXMonitors = { "Default", "Monitor 1", "Monitor 2", "Monitor 3", "Monitor 4", "Monitor 5", "Monitor 6", "Monitor 7", "Monitor 8" };
// The items the menu can leave out: bits of perf_hide (nhl::perf::kHide*).
struct Hidden { const char* id; const char* label; int bit; };
constexpr Hidden kXHidden[] = { { "g15", "Post effects", 1 }, { "g16", "Ice reflections", 2 }, { "g17", "Glass reflections", 4 }, { "g18", "Shadows", 8 },
                                { "g19", "Coaches", 16 }, { "g20", "Camera flashes", 32 }, { "g21", "Particles", 64 } };

// The presets of the game's menu (kGraphicsPresets, nhl_settings.h), in its order: a value for each key.
constexpr const char* kXPresetKeys[] = { "render_1080p", "supersampling", "ffx_effect", "scene_aa", "shadow_softness", "anisotropic", "crowd", "perf_hide", "fps_cap",
                                         "scene_resolution", "scene_msaa", "player_models", "player_ssao", "player_self_shadows" };
struct Preset {
    const char* name;
    const char* values[std::size(kXPresetKeys)];
    bool ask = false;       // picking it asks first: it takes things out of the picture
};
constexpr Preset kXPresets[] = { { "High", { "0", "2", "bilinear", "1", "0", "5", "0", "0", "-1", "100", "1", "0", "0", "0" } },
                                 { "Default", { "0", "1", "bilinear", "1", "0", "5", "0", "0", "-1", "100", "1", "0", "0", "0" } },
                                 { "Low", { "0", "1", "bilinear", "1", "0", "5", "0", "0", "-1", "100", "0", "0", "1", "1" } },
                                 { "Very Low", { "0", "1", "bilinear", "1", "0", "5", "0", "70", "-1", "75", "0", "1", "1", "1" }, true } };
constexpr const Preset& preset_named(std::string_view name)
{
    for (const Preset& p : kXPresets) if (name == p.name) return p;
    throw "no such preset";
}
constexpr const Preset& kXDefault = preset_named("Default");       // also what counts where the file says nothing
constexpr const Preset& kXVeryLow = preset_named("Very Low");
static_assert(kXVeryLow.ask);
// What the other keys count as.
constexpr const char* kXDefaults[][2] = { { "display_mode", "1" }, { "vsync", "1" }, { "shadow_filter_linear", "1" }, { "four_officials", "0" },
                                          { "window_width", "1920" }, { "window_height", "1080" }, { "monitor", "0" }, { "show_fps", "0" }, { "show_ping", "0" }, { "hud_corner", "1" },
                                          { "hud_box", "0" }, { "hud_details", "0" }, { "hud_low", "0" }, { "hud_graph", "0" }, { "goal_cards", "1" },
                                          { "ffx_cas_sharpness", "" }, { "ffx_fsr_sharpness", "" } };     // "": not saved yet

// Whether the file's settings are that preset, read as the game reads them.
bool is_preset(std::map<std::string, std::string>& video, const Preset& preset)
{
    auto yes = [](const std::string& v) { return v == "1" || v == "true"; };
    for (size_t k = 0; k < std::size(kXPresetKeys); k++) {
        const std::string key = kXPresetKeys[k], now = video[key], want = preset.values[k];
        if (key == "ffx_effect") { if (now != want) return false; }
        else if (key == "scene_aa" || key == "render_1080p" || key == "scene_msaa") { if (yes(now) != yes(want)) return false; }
        else if (key == "supersampling") { if (!yes(video["render_1080p"]) && std::max(atoi(now.c_str()), 1) != atoi(want.c_str())) return false; }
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

// The frame rates the game's menu offers (FpsCapChoices and FpsCapName, nhl_settings.h): with the
// monitor's own where the list has none next to it. The system may say it one too low, 59 for 59.94.
std::vector<int> frame_rates(int refresh)
{
    std::vector<int> all = { 0, 30, 40, 60, 90, 120, 144, 165, 240, -1 };
    if (refresh < 24 || refresh > 500) return all;
    for (const int n : all) if (n > 0 && std::abs(n - refresh) <= 1) return all;
    all.insert(std::find_if(all.begin() + 1, all.end(), [&](int n) { return n < 0 || n > refresh; }), refresh);
    return all;
}
std::string rate_name(int n) { return n == 0 ? "Game default (30 / 60)" : n < 0 ? "Uncapped" : std::to_string(n) + " fps"; }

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
        for (size_t k = 0; k < std::size(kXPresetKeys); k++) video[kXPresetKeys[k]] = now.count(kXPresetKeys[k]) ? now.at(kXPresetKeys[k]) : kXDefault.values[k];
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
    // B and Escape lead from the question before Very Low back to the page.
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    if (view == View::VeryLow && (!ImGui::GetIO().NavVisible || (area != Area::Menu && area != Area::Bar)) && !had_popup && g.OpenPopupStack.empty()
        && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
        stepped_back = true;
        leave_view();
        jumping = true;
    }
    if (std::exchange(enter, false)) jump(view == View::VeryLow ? "no" : xbox_game ? "g4" : "g0");
    ImGui::SetCursorScreenPos(o);
    ImGui::BeginChild("graphics", size, ImGuiChildFlags_NavFlattened);      // scrolls when the window is small
    const ImVec2 at = ImGui::GetCursorScreenPos() + ImVec2(40 * S, 28 * S);
    const float room = size.x - 80 * S, gap = 16 * S, rh = 50 * S, pad = 16 * S;
    const bool two = room >= (xbox_game ? 660 : 600) * S;      // the longest label beside its list
    const float w = std::min(two ? std::floor((room - gap) / 2) : room, 520 * S);
    text(at, "Graphics", 26, C.text, Font::Bold);

    ImVec2 p;
    int row = 0, column = -1;
    auto card = [&](ImVec2 a, const char* title, int rows) {
        if (title) text(a, title, 14, C.text, Font::Bold);
        p = a + ImVec2(0, title ? 28 * S : 0);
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

    auto apply = [&](const Preset& preset) {
        std::vector<std::pair<const char*, const char*>> values;
        for (size_t k = 0; k < std::size(kXPresetKeys); k++) values.push_back({ kXPresetKeys[k], preset.values[k] });
        set_video(values);
    };
    if (view == View::VeryLow) {
        p = at + ImVec2(0, 52 * S);
        p.y += text(p, "Very Low lowers the 3D resolution and edge smoothing, turns off reflections and particles, and shows simpler players in close-ups.", 14, C.text, Font::Regular, std::min(room, 760 * S)).y + 20 * S;
        const float bw = button_width("Use Very Low"), bh = 32 * S;
        if (button("yes", p, ImVec2(bw, bh), "Use Very Low", Kind::Primary)) {
            apply(kXVeryLow);
            show(View::Main, "g4");
            jumping = !ImGui::IsMouseReleased(0);
        }
        focus_on("yes");
        if (button("no", p + ImVec2(bw + 10 * S, 0), ImVec2(button_width("Cancel"), bh), "Cancel", Kind::Quiet)) leave_view();
        focus_on("no");
        ImGui::EndChild();
        return;
    }

    columns_begin();
    const ImVec2 left = at + ImVec2(0, 48 * S);
    if (xbox_game) {
        // The monitor's rate, looked up again from time to time: the player can change it meanwhile.
        static int refresh = 0, refresh_of = -1;
        static double refresh_at = 0;
        if (const int monitor = atoi(video["monitor"].c_str()); monitor != refresh_of || ImGui::GetTime() > refresh_at + 2) {
            refresh = plat::refresh_rate(refresh_of = monitor);
            refresh_at = ImGui::GetTime();
        }
        int displays = 0;
        SDL_free(SDL_GetDisplays(&displays));
        const bool windowed = video["display_mode"] == "0", monitors = displays > 1 || video["monitor"] != "0", sharpens = video["ffx_effect"] != "bilinear";
        auto yes = [](const std::string& v) { return v == "1" || v == "true"; };
        // A dropdown as wide as its longest name.
        auto wide = [&](const char* id, const char* label, const std::string& now, const std::vector<const char*>& names, int chosen) {
            float width = std::max(box.x, measure(now, 14).x + 36 * S);
            for (const char* name : names) width = std::max(width, measure(name, 14).x + 36 * S);
            const int n = dropdown(id, next(label) - ImVec2(width, box.y / 2), ImVec2(width, box.y), now, names, chosen);
            place(id, column);
            return n;
        };
        auto choice = [&](const Setting& s) {
            const int i = index_of(s, video[s.key]);
            if (const int n = wide(s.id, s.label, i < 0 ? video[s.key] : s.names[i], s.names, i); n >= 0) set_video({ { s.key, s.values[n] } });
        };
        // The cards of one column, one under the other.
        auto below = [&](const char* title, int rows) {
            const int now = column;
            card(ImVec2(p.x, p.y + 24 * S), title, rows);
            column = now;
        };

        card(left, nullptr, 1);
        column = 0;
        int preset = -1;
        std::vector<const char*> presets;
        for (const Preset& x : kXPresets) {
            if (is_preset(video, x)) preset = (int)presets.size();
            presets.push_back(x.name);
        }
        if (const int n = wide("g4", "Preset", preset < 0 ? "Custom" : presets[preset], presets, preset); n >= 0) {
            if (kXPresets[n].ask && preset != n) show(View::VeryLow, "no");
            else apply(kXPresets[n]);
        }

        below("Frame rate", 2);
        const std::vector<int> rates = frame_rates(refresh);
        std::vector<std::string> rate_names;
        for (const int n : rates) rate_names.push_back(rate_name(n));
        std::vector<const char*> rate_list;
        for (const std::string& n : rate_names) rate_list.push_back(n.c_str());
        const int cap = atoi(video["fps_cap"].c_str());
        const auto known_rate = std::find(rates.begin(), rates.end(), cap);
        if (const int n = wide("g2", "Frame rate", rate_name(cap), rate_list, known_rate == rates.end() ? -1 : int(known_rate - rates.begin())); n >= 0)
            set_video({ { "fps_cap", std::to_string(rates[n]).c_str() } });
        on_off("g3", "V-Sync", "vsync", "1", "0");

        below("Display", 1 + windowed + monitors);
        const int mode = index_of(kXMode, video["display_mode"]);
        if (const int n = wide(kXMode.id, kXMode.label, mode < 0 ? video["display_mode"] : kXMode.names[mode], kXMode.names, mode); n == 0)
            set_video({ { "display_mode", "0" }, { "fullscreen", "0" } });
        else if (n > 0)
            set_video({ { "display_mode", kXMode.values[n] }, { "fullscreen", "1" }, { "fullscreen_kind", kXMode.values[n] } });    // the last: where F11 goes
        if (windowed) {
            int size_now = -1;
            for (int i = 0; i < (int)std::size(kXSize); i++) if (video["window_width"] == kXSize[i][0] && video["window_height"] == kXSize[i][1]) size_now = i;
            if (const int n = wide("g12", "Window size", size_now < 0 ? video["window_width"] + " x " + video["window_height"] : kXSizes[size_now], kXSizes, size_now); n >= 0)
                set_video({ { "window_width", kXSize[n][0] }, { "window_height", kXSize[n][1] } });
        }
        if (monitors) {
            const std::vector<const char*> names(kXMonitors.begin(), kXMonitors.begin() + std::clamp(displays + 1, 1, (int)kXMonitors.size()));
            const int monitor = atoi(video["monitor"].c_str()), known = monitor >= 0 && monitor < (int)names.size() ? monitor : -1;
            if (const int n = wide("g13", "Monitor", known < 0 ? "Monitor " + video["monitor"] : names[known], names, known); n >= 0)
                set_video({ { "monitor", std::to_string(n).c_str() } });
        }

        below("Image quality", 7 + sharpens + (int)std::size(kXPlayers));
        // 1080p has a key of its own, which wins; the others are multiples of 720p.
        const int multiple = atoi(video["supersampling"].c_str());
        const int scale = yes(video["render_1080p"]) ? 1 : multiple == 2 || multiple == 3 ? multiple : 0;
        if (const int n = wide("g1", "Internal render resolution", kXScales[scale], kXScales, scale); n >= 0)
            set_video({ { "render_1080p", n == 1 ? "1" : "0" }, { "supersampling", n == 3 ? "3" : n == 2 ? "2" : "1" } });
        const int saved = atoi(video["scene_resolution"].c_str());
        int scene = 0;
        if (saved >= 50 && saved <= 100) while (saved < kXScenes[scene]) scene++;
        if (scale == 0) {
            if (const int n = wide("g22", "3D scene resolution", kXScene[scene], kXScene, scene); n >= 0)
                set_video({ { "scene_resolution", std::to_string(kXScenes[n]).c_str() } });
        } else {        // only the 720p render has it
            const ImVec2 r = next("3D scene resolution"), size_of = measure(kXScene[scene], 14);
            text(r - ImVec2(size_of.x + 10 * S, size_of.y / 2), kXScene[scene], 14, C.dim);
        }
        // Both keys at once, written as the game writes them.
        auto set_sharpness = [&](int percent) {
            const std::string cas = std::to_string(percent / 100.), fsr = std::to_string((100 - percent) / 50.);
            set_video({ { "ffx_cas_sharpness", cas.c_str() }, { "ffx_fsr_sharpness", fsr.c_str() } });
        };
        const std::string effect = video["ffx_effect"];
        choice(kXEffect);
        if (video["ffx_effect"] != effect && video["ffx_effect"] != "bilinear" && (video["ffx_cas_sharpness"].empty() || video["ffx_fsr_sharpness"].empty())) set_sharpness(50);
        if (sharpens) {
            const int percent = sharpness(video["ffx_effect"], video["ffx_cas_sharpness"], video["ffx_fsr_sharpness"]);
            if (const int n = wide("g14", "Sharpness", std::to_string(percent) + "%", kXSharp, percent % 10 ? -1 : percent / 10); n >= 0) set_sharpness(n * 10);
        }
        choice(kXFilter);
        const int aa = yes(video["scene_aa"]);
        if (const int n = wide("g5", "Anti-aliasing", kXAa[aa], kXAa, aa); n >= 0) set_video({ { "scene_aa", n ? "1" : "0" } });
        if (scale == 0) on_off("g24", "2x MSAA", "scene_msaa", "1", "0");
        else {          // only the 720p render can do without it
            const char* shown = yes(video["scene_msaa"]) ? "On" : "Off";
            const ImVec2 r = next("2x MSAA"), size_of = measure(shown, 14);
            text(r - ImVec2(size_of.x + 10 * S, size_of.y / 2), shown, 14, C.dim);
        }
        on_off("g7", "Soft shadows", "shadow_filter_linear", "1", "0");
        for (const Setting& s : kXPlayers) choice(s);
        const float left_end = p.y;

        card(two ? left + ImVec2(w + gap, 0) : ImVec2(left.x, p.y + 24 * S), "Performance", 2 + (int)std::size(kXHidden));
        column = two ? 1 : 0;
        choice(kXCrowd);
        for (const Hidden& item : kXHidden) {
            const int hidden = atoi(video["perf_hide"].c_str());
            bool shown = !(hidden & item.bit);
            if (toggle(item.id, next(item.label) - ImVec2(box.x, box.y / 2), box, &shown))
                set_video({ { "perf_hide", std::to_string((shown ? hidden & ~item.bit : hidden | item.bit) & ~128).c_str() } });     // 128: the officials, a key of their own
            place(item.id, column);
        }
        on_off("g23", "Four officials", "four_officials", "1", "0");

        // These show together with the frame rate.
        auto with_fps = [&](const char* id, const char* label, const char* key) {
            if (yes(video["show_fps"])) return on_off(id, label, key, "1", "0");
            const char* shown = yes(video[key]) ? "On" : "Off";
            const ImVec2 r = next(label), size_of = measure(shown, 14);
            text(r - ImVec2(size_of.x + 10 * S, size_of.y / 2), shown, 14, C.dim);
        };
        below("On-screen counter", 7);
        on_off("g28", "FPS", "show_fps", "1", "0");
        with_fps("g32", "Frame details", "hud_details");
        with_fps("g33", "1% low", "hud_low");
        with_fps("g34", "Frame time graph", "hud_graph");
        on_off("g29", "Ping", "show_ping", "1", "0");
        choice(kXCorner);
        on_off("g31", "Background box", "hud_box", "1", "0");

        below("Goal cards", 1);
        on_off("g35", "Show goal cards", "goal_cards", "1", "0");
        columns_end();
        ImGui::SetCursorScreenPos(ImVec2(at.x, std::max(p.y, left_end) + 28 * S));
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
