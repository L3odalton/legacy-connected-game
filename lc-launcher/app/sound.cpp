// The page Sound: the volumes and the voice chat of the Xbox 360 build, in its own settings file (xbox.h). Names, order,
// keys and what counts without a key are those of the game (rinkside, shared/media/volumes.cpp); the
// first seven are the game's own Volume Settings. Every change is saved at once.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <utility>

#include "cards.h"
#include "imgui_internal.h"
#include "look.h"
#include "pages.h"
#include "plat.h"
#include "xbox.h"

using namespace look;

namespace {
struct Volume { const char* id; const char* label; const char* key; int fallback; };
constexpr int kMax = 10;
constexpr Volume kVolumes[] = { { "v0", "Commentary", "volume_commentary", 8 }, { "v1", "Menu Music", "volume_menu_music", 5 },
                                { "v2", "Arena Music", "volume_arena_music", 5 }, { "v3", "SFX", "volume_sfx", 8 },
                                { "v4", "Crowd", "volume_crowd", 8 }, { "v5", "Arena Announcer", "volume_announcer", 8 },
                                { "v6", "Goal Horn", "volume_goal_horn", 8 }, { "v7", "Period Horn", "volume_period_horn", kMax },
                                { "v8", "Goal Songs", "volume_goal_songs", 7 }, { "v9", "Custom Music", "usermusic_gain", 7 } };
constexpr int kCustom = (int)std::size(kVolumes) - 1;       // kept in dB

// 2 dB a step, 0 is silence: Low, Medium, High and Max of the page Music (0, 6, 12, 18 dB) are 1, 4, 7 and 10.
int level_of(double db) { return db <= -30 ? 0 : std::clamp((int)std::lround((db - 12) / 2) + 7, 1, kMax); }
int db_of(int level) { return level ? 12 + 2 * (level - 7) : -60; }

// Voice chat, as the page Voice of the game's menu has it (rinkside, online/client/social/voice.cpp). The
// keys are Windows' numbers for them.
const App::Choices kMode = { "vc1", "Microphone", "voice_mode", "0", { "Open mic", "Push to talk" }, { "0", "1" } },
    kKey = { "vc2", "Push-to-talk key", "voice_ptt_key", "86", { "V", "Caps Lock", "Left Alt", "Mouse 4", "Mouse 5" }, { "86", "20", "164", "5", "6" } },
    kSensitivity = { "vc3", "Sensitivity", "voice_sensitivity", "1", { "Low", "Medium", "High" }, { "0", "1", "2" } };
constexpr int kLoudest = 200;                               // percent
}  // namespace

void App::draw_sound(ImVec2 o, ImVec2 size)
{
    if (sound_read < 0 || (ImGui::GetTime() > sound_read + 1 && !ImGui::IsAnyItemActive())) {      // the game's menus change them too
        sound_read = ImGui::GetTime();
        const auto now = xbox::settings(dir);
        volumes.clear();
        for (const Volume& v : kVolumes) {
            const int n = now.count(v.key) ? atoi(now.at(v.key).c_str()) : v.fallback;
            volumes.push_back(n >= 0 && n <= kMax ? n : v.fallback);
        }
        volumes[kCustom] = level_of(atof(xbox::music_gain(dir).c_str()));
    }
    if (std::exchange(enter, false)) jump(kVolumes[0].id);
    ImGui::SetCursorScreenPos(o);
    ImGui::BeginChild("sound", size, ImGuiChildFlags_NavFlattened);     // scrolls when the window is small
    const ImVec2 at = ImGui::GetCursorScreenPos() + ImVec2(40 * S, 28 * S);
    const float w = std::min(size.x - 80 * S, 520 * S), rh = 44 * S, pad = 16 * S;
    text(at, "Sound", 26, C.text, Font::Bold);

    // Left and right turn the volume that is selected; B leads back to the menu.
    const ImGuiDir way = area == Area::Page ? pressed_way() : ImGuiDir_None;
    const int step = (way == ImGuiDir_Right) - (way == ImGuiDir_Left);
    bool held = false;
    columns_begin();
    ImVec2 p = at + ImVec2(0, 48 * S);
    panel(p, p + ImVec2(w, std::size(kVolumes) * rh));
    for (int i = 0; i < (int)std::size(kVolumes); i++) {
        const Volume& v = kVolumes[i];
        if (i) ImGui::GetWindowDrawList()->AddLine(p + ImVec2(pad, 0), p + ImVec2(w - pad, 0), C.line, S);
        text(p + ImVec2(pad, (rh - measure(v.label, 14).y) / 2), v.label, 14, C.text);
        if (slider(v.id, p + ImVec2(pad, 2 * S), ImVec2(w - 2 * pad, rh - 4 * S), std::min(220 * S, w / 2), &volumes[i], kMax, step))
            xbox::set(dir, { { v.key, std::to_string(i == kCustom ? db_of(volumes[i]) : volumes[i]) } });
        held |= step && ImGui::IsItemFocused();
        place(v.id, 0);
        p.y += rh;
    }

    read_game_set();
    Cards c{ w };
    c.open(ImVec2(p.x, p.y + 24 * S), "Voice chat", 7 * Cards::kRow * S);
    game_switch(c, "vc0", "Voice chat", "voice", true, 0);
    game_choice(c, kMode, 0);
    game_choice(c, game_value(kMode.key, kMode.fallback) == "1" ? kKey : kSensitivity, 0);
    static std::vector<std::string> mics;
    static double mics_read = -1;                           // a microphone can be plugged in meanwhile
    if (mics_read < 0 || (ImGui::GetTime() > mics_read + 3 && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))) {
        mics = plat::microphones();
        mics_read = ImGui::GetTime();
    }
    Choices input = { "vc4", "Input device", "voice_input_device", "", { "System default" }, { "" }, " (not connected)" };
    for (const std::string& m : mics) { input.names.push_back(m.c_str()); input.values.push_back(m.c_str()); }
    game_choice(c, input, 0);
    auto loudness = [&](const char* id, const char* label, const char* key) {
        int percent = std::clamp(atoi(game_value(key, "100").c_str()), 0, kLoudest);
        const ImVec2 r = c.next(label), box(w - 2 * pad, Cards::kRow * S - 4 * S);
        if (slider(id, r - ImVec2(box.x, box.y / 2), box, std::min(220 * S, w / 2), &percent, kLoudest, 10 * step, "%")) set_game(key, std::to_string(percent));
        else if (ImGui::IsItemActive()) game_set[key] = std::to_string(percent);        // while the mouse holds it
        held |= step && ImGui::IsItemFocused();
        place(id, 0);
    };
    loudness("vc5", "Voice chat volume", "voice_volume");
    loudness("vc6", "Microphone volume", "voice_mic_volume");
    game_switch(c, "vc7", "Mute microphone", "voice_mic_muted", false, 0);
    p.y = c.p.y;
    columns_end();
    if (held) steered = true;       // the direction does not also leave the page

    ImGui::SetCursorScreenPos(ImVec2(at.x, p.y + 28 * S));
    ImGui::Dummy(ImVec2(1, 1));
    ImGui::EndChild();
}
