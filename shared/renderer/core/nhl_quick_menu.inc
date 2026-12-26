// The F1 menu, the invite card and the friend picker without RinkSide's services (nhl_overlay.cpp includes
// this; the look is in quick_menu_view.h). With a RinkSide account their own menu stays: PlainMenu() decides,
// and nothing of theirs is taken out, so new versions of it merge.

namespace {

namespace quick = nhl::ui::quick;

bool g_quick_keyboard = false;  // the player's last press was a key: the legends name keys

// A page or prompt's buttons, from the pad and the keyboard: presses, and repeats for the directions.
struct QuickInput {
  bool a = false, b = false, x = false, y = false, lb = false, rb = false;
  int dx = 0, dy = 0;
};
struct QuickPad {
  uint16_t prev = 0xFFFF;  // a button held when the page opens does nothing
  int dir = 9;             // the direction held, 0 none, +-1 vertical, +-2 horizontal, 9 not looked yet
  double next = 0;
  void Reset() { *this = {}; }

  QuickInput Read(ImGuiIO& io, const PadState& pad) {
    QuickInput in;
    const uint16_t pressed = pad.buttons & ~prev;
    prev = pad.buttons;
    in.a = pressed & kPadA, in.b = pressed & kPadB, in.x = pressed & kPadX, in.y = pressed & kPadY;
    in.lb = pressed & kPadLShoulder, in.rb = pressed & kPadRShoulder;
    const int held = (pad.buttons & kPadDpadUp) || pad.ly > 0.55f     ? -1
                     : (pad.buttons & kPadDpadDown) || pad.ly < -0.55f ? 1
                     : (pad.buttons & kPadDpadLeft) || pad.lx < -0.55f ? -2
                     : (pad.buttons & kPadDpadRight) || pad.lx > 0.55f ? 2
                                                                       : 0;
    const double now = ImGui::GetTime();
    int step = 0;
    if (dir == 9) {
      if (!held) dir = 0;
    } else if (held != dir) {
      dir = step = held;
      next = now + 0.4;
    } else if (held && now >= next) {
      step = held;
      next = now + 0.1;
    }
    if (step == 1 || step == -1) in.dy = step;
    if (step == 2 || step == -2) in.dx = step / 2;
    if (pressed || step) g_quick_keyboard = false;

    if (nhl::g_chat_typing.load(std::memory_order_relaxed) || io.WantTextInput) return in;
    bool key = false;
    const auto down = [&](ImGuiKey k, bool repeat = false) {
      const bool on = ImGui::IsKeyPressed(k, repeat);
      key |= on;
      return on;
    };
    for (ImGuiKey k : {ImGuiKey_Enter, ImGuiKey_KeypadEnter}) in.a |= down(k);
    for (ImGuiKey k : {ImGuiKey_Backspace, ImGuiKey_Escape}) in.b |= down(k);
    in.x |= down(ImGuiKey_X), in.y |= down(ImGuiKey_Y);
    in.lb |= down(ImGuiKey_PageUp), in.rb |= down(ImGuiKey_PageDown);
    if (down(ImGuiKey_UpArrow, true)) in.dy = -1;
    if (down(ImGuiKey_DownArrow, true)) in.dy = 1;
    if (down(ImGuiKey_LeftArrow, true)) in.dx = -1;
    if (down(ImGuiKey_RightArrow, true)) in.dx = 1;
    if (key || !pad.connected) g_quick_keyboard = true;
    return in;
  }
};

const char* InviteKindName(nhl::online::InviteKind kind) {
  switch (kind) {
    case nhl::online::InviteKind::Friendly: return "Friendly";
    case nhl::online::InviteKind::LeagueGame: return "GM Connected";
    case nhl::online::InviteKind::League: return "GM Connected league";
    default: return "Invite";
  }
}

// What an invited friend's row says, by InviteFriend::invite.
const char* InviteStateName(const nhl::online::InviteFriend& f) {
  static const char* const kStates[] = {"Online", "Sending", "Sent", "Not in the game", "No answer"};
  return f.online ? kStates[std::clamp(f.invite, 0, 4)] : "Offline";
}

quick::Row FriendRow(const nhl::online::InviteFriend& f) {
  quick::Row row;
  row.label = f.name;
  row.value = InviteStateName(f);
  row.dim = !f.online;
  row.dot = f.online ? quick::color::kGood : quick::color::kLine;
  if (f.invite == 2) row.value_ink = quick::color::kGood;
  return row;
}

// The game shows its menus, a league's hub or a lobby: the places an invite card may come up. Never while
// the game starts, a match or a league loads, or a match is on.
// - menu_kbm follows the game's files: Boot() is Finished from the first menu on; MatchLoading() is not None
//   from a match's loading screen until a menu file opens again; LeagueLoading() is the hub's loading screen.
// - InGameplay(): the game asks for its gameplay frame rate (a pause menu alone would not tell, the phase does).
// - An online game that was played holds the card back until it is left: its results screen is a menu, but
//   the other player is still there.
bool MenusShown() {
  static bool played = false;
  const bool match = nhl::menu_kbm::MatchLoading() != nhl::menu_kbm::MatchPhase::None ||
                     nhl::frame_pacing::InGameplay();
  const bool online = nhl::online::InOnlineGame();
  if (match) played = true;
  else if (!online) played = false;
  return nhl::menu_kbm::Boot() == nhl::menu_kbm::BootScreen::Finished && !match && !(played && online) &&
         !nhl::menu_kbm::LeagueLoading();
}

// Accepting leads out of what is on: never from a loading screen.
bool AcceptAllowed() {
  const auto phase = nhl::menu_kbm::MatchLoading();
  return nhl::menu_kbm::Boot() == nhl::menu_kbm::BootScreen::Finished && !nhl::menu_kbm::LeagueLoading() &&
         (phase == nhl::menu_kbm::MatchPhase::None || phase == nhl::menu_kbm::MatchPhase::Scoreboard);
}

// One setting of the menu: its row and what a step does to it.
struct QuickSetting {
  quick::Row row;
  std::function<void(int)> step;  // -1 or 1
};

// The pages, in the tabs' order.
enum QuickPage { kQuickFriends, kQuickDisplay, kQuickGraphics, kQuickOverlay, kQuickSound, kQuickController,
                 kQuickPages };

// What of the saved settings acts only from the next start, as it was when the game started: a row whose
// value differs from it says so.
struct RestartValues {
  int render = 0, cap = 0, monitor = 0, sharpness_cas = 0, sharpness_fsr = 0;
  std::string effect;
  bool vsync = true, coaches_hidden = false;
} g_boot_values;

void CaptureRestartValues() {
  const nhl::SettingsBatch batch;
  RestartValues& b = g_boot_values;
  b.render = nhl::LoadRenderResolutionIndex();
  b.cap = nhl::LoadFpsCap(nhl::kDefaultFpsCap);
  b.monitor = nhl::LoadMonitor(/*fallback=*/0);
  b.effect = nhl::LoadFfxEffect(/*fallback=*/"bilinear");
  b.sharpness_cas = nhl::LoadFfxSharpnessPercent("cas");
  b.sharpness_fsr = nhl::LoadFfxSharpnessPercent("fsr");
  b.vsync = nhl::LoadVsync(REXCVAR_GET(vsync));
  b.coaches_hidden = nhl::LoadPerfHide(0) & nhl::perf::kHideCoaches;
}

// The settings read from the file for a page: when it is entered, after a change, and every second
// (the launcher writes the same file).
struct QuickSaved {
  int window_w = 0, window_h = 0, monitor = 0, render = 0, scene = 100, cap = 0, preset = 0, sharpness = 0;
  bool aa = true, vsync = true, mute_extra = false;
  std::string effect, rumble, dead_left, dead_right;

  void Read() {
    const nhl::SettingsBatch batch;
    window_w = nhl::LoadWindowWidth(1920), window_h = nhl::LoadWindowHeight(1080);
    monitor = nhl::LoadMonitor(/*fallback=*/0);
    render = nhl::LoadRenderResolutionIndex();
    scene = nhl::LoadSceneResolution(/*fallback=*/100);
    cap = nhl::LoadFpsCap(nhl::kDefaultFpsCap);
    preset = nhl::LoadGraphicsPreset();
    effect = nhl::LoadFfxEffect(/*fallback=*/"bilinear");
    sharpness = nhl::LoadFfxSharpnessPercent(effect);
    aa = nhl::LoadSceneAa(/*fallback=*/true);
    vsync = nhl::LoadVsync(REXCVAR_GET(vsync));
    mute_extra = nhl::LoadBool("pad_mute_p2", false);
    rumble = nhl::LoadString("pad_rumble", "100");
    dead_left = nhl::LoadString("pad_ls_deadzone", "");
    dead_right = nhl::LoadString("pad_rs_deadzone", "");
  }
};

// What a page's rows read and change.
struct QuickContext {
  const QuickSaved& saved;
  bool *show_fps, *show_ping, *box, *details, *low, *graph;
  int *corner, *menu_scale;
  bool* ask_very_low;
  bool* preset_picked;  // a preset was picked since the start
  const std::function<void(int)>& set_display_mode;
  const std::function<int()>& display_mode;
  const std::function<void(int, int)>& set_window_size;
  std::function<void(int)> vibrate;  // a short sample at this percent
};

// A page's rows. Values, names and defaults are the launcher's; a value written by hand that is none of a
// list is shown as it is, and kept until the row is changed.
std::vector<QuickSetting> QuickSettings(int page, const QuickContext& ctx) {
  namespace mc = nhl::menu_choices;
  namespace pm = nhl::player_models;
  const QuickSaved& saved = ctx.saved;
  const RestartValues& boot = g_boot_values;
  std::vector<QuickSetting> out;
  const auto choice = [&](const char* label, std::vector<std::string> names, int now, std::function<void(int)> set,
                          const std::string& other = "Custom") {
    const int count = int(names.size());
    QuickSetting s;
    s.row.type = quick::Row::kChoice;
    s.row.label = label;
    s.row.value = now >= 0 && now < count ? names[size_t(now)] : other;
    s.step = [=](int dir) { set(now < 0 ? 0 : (now + dir + count) % count); };
    out.push_back(std::move(s));
  };
  const auto toggle = [&](const char* label, bool now, std::function<void(bool)> set) {
    choice(label, {"Off", "On"}, now ? 1 : 0, [set](int v) { set(v == 1); });
  };
  const auto list = [](const auto& names) {
    return std::vector<std::string>(std::begin(names), std::end(names));
  };
  const auto restart = [&](bool needed) { out.back().row.restart = needed; };
  const bool coaches_wait = bool(nhl::perf::GetHidden() & nhl::perf::kHideCoaches) != boot.coaches_hidden;

  if (page == kQuickDisplay) {
    const int mode = ctx.display_mode ? ctx.display_mode() : -1;
    if (ctx.set_display_mode && mode >= 0)
      choice("Display", {"Windowed", "Borderless", "Fullscreen"}, mode, ctx.set_display_mode);
    if (mode == nhl::kWindowed) {
      static constexpr int kW[] = {1280, 1920, 2560, 3840}, kH[] = {720, 1080, 1440, 2160};
      int size = -1;
      for (int i = 0; i < 4; ++i)
        if (kW[i] == saved.window_w && kH[i] == saved.window_h) size = i;
      choice("Window size", {"720p", "1080p", "1440p", "2160p"}, size,
             [set = ctx.set_window_size](int i) {
               nhl::SaveWindowSize(kW[i], kH[i]);
               if (set) set(kW[i], kH[i]);
             },
             std::to_string(saved.window_w) + " x " + std::to_string(saved.window_h));
    }
    // The SDK counts the monitors as EnumDisplayMonitors lists them.
#ifdef _WIN32
    const int monitors = std::min(GetSystemMetrics(SM_CMONITORS), 16);
#else
    const int monitors = 1;
#endif
    if (monitors > 1 || saved.monitor > 0) {
      std::vector<std::string> names{"Default"};
      for (int i = 1; i <= monitors; ++i) names.push_back("Monitor " + std::to_string(i));
      choice("Monitor", names, saved.monitor <= monitors ? saved.monitor : -1, [](int v) { nhl::SaveMonitor(v); },
             "Monitor " + std::to_string(saved.monitor));
      restart(saved.monitor != boot.monitor);
    }
    {
      std::vector<std::string> names;
      int at = -1;
      for (const auto& r : mc::kResolutions) {
        if (r.render == saved.render && (saved.render != 0 || r.scene == saved.scene)) at = int(names.size());
        names.push_back(r.name);
      }
      choice("Resolution", names, at,
             [live = boot.render == 0](int i) {
               const auto& r = mc::kResolutions[i];
               nhl::SaveRenderResolutionIndex(r.render);
               nhl::SaveSceneResolution(r.scene);
               if (!live) return;  // the running picture is larger than 720p: from the next start
               REXCVAR_SET(scene_resolution_percent, r.scene);
               REXCVAR_SET(skip_unread_resolves, r.scene < 100);
             },
             std::to_string(720 * saved.scene / 100) + "p");
      restart(saved.render != boot.render);
    }
#if defined(REX_HAS_FIDELITYFX_SDK)
    {
      int at = -1;
      for (int i = 0; i < int(std::size(mc::kEffects)); ++i)
        if (saved.effect == mc::kEffects[i]) at = i;
      choice("Scaling filter", list(mc::kEffectNames), at,
             [](int i) {
               nhl::SaveFfxEffect(mc::kEffects[i]);
               if (i != 0 && !nhl::HasFfxSharpness()) nhl::SaveFfxSharpnessPercent(nhl::kDefaultFfxSharpness);
             },
             saved.effect);
      restart(saved.effect != boot.effect);
      if (saved.effect != "bilinear") {
        std::vector<std::string> names;
        for (int percent = 0; percent <= 100; percent += 10) names.push_back(std::to_string(percent) + "%");
        choice("Sharpness", names, saved.sharpness % 10 ? -1 : saved.sharpness / 10,
               [](int i) { nhl::SaveFfxSharpnessPercent(i * 10); }, std::to_string(saved.sharpness) + "%");
        restart(saved.sharpness != (saved.effect == "cas" ? boot.sharpness_cas : boot.sharpness_fsr));
      }
    }
#endif
    {
      const std::vector<int> caps = nhl::FpsCapChoices(int(std::lround(rex::ui::Presenter::GetDisplayTiming().refresh_hz)));
      std::vector<std::string> names;
      for (const int cap : caps) names.push_back(nhl::FpsCapName(cap));
      const auto found = std::find(caps.begin(), caps.end(), saved.cap);
      choice("Frame rate", names, found == caps.end() ? -1 : int(found - caps.begin()),
             [caps](int i) { nhl::SaveFpsCap(caps[size_t(i)]); }, nhl::FpsCapName(saved.cap));
      restart(saved.cap != boot.cap);
    }
    toggle("V-Sync", saved.vsync, [](bool v) {
      REXCVAR_SET(vsync, v);
      nhl::SaveVsync(v);
    });
    restart(saved.vsync != boot.vsync);
    {
      static constexpr int kScales[] = {80, 90, 100, 110, 125};
      int at = -1;
      for (int i = 0; i < int(std::size(kScales)); ++i)
        if (kScales[i] == *ctx.menu_scale) at = i;
      choice("F1 menu size", {"80%", "90%", "100%", "110%", "125%"}, at,
             [scale = ctx.menu_scale](int i) { nhl::SaveMenuScale(*scale = kScales[i]); },
             std::to_string(*ctx.menu_scale) + "%");
    }
  } else if (page == kQuickGraphics) {
    {
      std::vector<std::string> names{"High", "Default", "Low", "Very Low"};
      choice("Preset", names, saved.preset == nhl::kPresetCustom ? -1 : saved.preset,
             [now = saved.preset, ask = ctx.ask_very_low, picked = ctx.preset_picked](int i) {
               // Very Low costs visibly much of the picture: it is set only after a yes.
               if (i == nhl::kPresetVeryLow && now != i) {
                 *ask = true;
                 return;
               }
               *picked = true;
               ApplyGraphicsPreset(nhl::kGraphicsPresets[i]);
             });
      restart(*ctx.preset_picked && (saved.render != boot.render || saved.cap != boot.cap ||
                                     saved.effect != boot.effect || coaches_wait));
    }
    choice("Anti-aliasing", list(mc::kAa), saved.aa ? 1 : 0, [](int v) {
      REXCVAR_SET(skip_guest_fxaa, v == 0);
      nhl::SaveSceneAa(v == 1);
    });
    if (saved.render == 0)  // above 720p it is always on
      toggle("2x MSAA", REXCVAR_GET(scene_msaa), [](bool v) {
        REXCVAR_SET(scene_msaa, v);
        nhl::SaveSceneMsaa(v);
      });
    const int aniso = REXCVAR_GET(anisotropic_override);
    choice("Texture filtering", {"Off", "1x", "2x", "4x", "8x", "16x"}, aniso < 0 || aniso > 5 ? 5 : aniso, [](int v) {
      REXCVAR_SET(anisotropic_override, v);
      nhl::SaveAnisotropic(v);
    });
    toggle("Soft shadows", REXCVAR_GET(shadow_filter_linear), [](bool v) {
      REXCVAR_SET(shadow_filter_linear, v);
      nhl::SaveShadowFilterLinear(v);
    });
    const auto model = [&](const char* label, const auto& names, pm::Item item, void (*save)(int)) {
      choice(label, list(names), pm::Get(item), [item, save](int v) {
        pm::Set(item, v);
        save(v);
      });
    };
    model("Player models", mc::kModels, pm::kModels, nhl::SavePlayerModels);
    model("Player ambient occlusion", mc::kPass, pm::kAmbientOcclusion, nhl::SavePlayerSsao);
    model("Player self shadows", mc::kPass, pm::kSelfShadows, nhl::SavePlayerSelfShadows);
    choice("Crowd", list(mc::kCrowd), nhl::perf::GetCrowdMode(), [](int v) {
      nhl::perf::SetCrowdMode(v);
      nhl::SaveCrowdMode(v);
    });
    static constexpr struct {
      const char* label;
      uint32_t bit;
    } kShown[] = {{"Post effects", nhl::perf::kHidePostFx},
                  {"Ice reflections", nhl::perf::kHideIceReflection},
                  {"Glass reflections", nhl::perf::kHideGlassReflection},
                  {"Shadows", nhl::perf::kHideShadows},
                  {"Coaches", nhl::perf::kHideCoaches},
                  {"Camera flashes", nhl::perf::kHideCrowdFlashes},
                  {"Particles", nhl::perf::kHideParticles},
                  {"Four officials", nhl::perf::kHideExtraOfficials}};
    for (const auto& item : kShown) {
      toggle(item.label, !(nhl::perf::GetHidden() & item.bit), [bit = item.bit](bool shown) {
        const uint32_t next = shown ? nhl::perf::GetHidden() & ~bit : nhl::perf::GetHidden() | bit;
        nhl::perf::SetHidden(next);
        if (bit == nhl::perf::kHideExtraOfficials) nhl::SaveFourOfficials(shown);
        else nhl::SavePerfHide(next & ~uint32_t(nhl::perf::kHideExtraOfficials));
      });
      if (item.bit == nhl::perf::kHideCoaches) restart(coaches_wait);
    }
  } else if (page == kQuickOverlay) {
    const auto counter = [&](const char* label, bool* value, void (*save)(bool)) {
      toggle(label, *value, [value, save](bool v) { save(*value = v); });
    };
    counter("FPS", ctx.show_fps, nhl::SaveShowFps);
    counter("Ping", ctx.show_ping, nhl::SaveShowPing);
    // These show with the FPS.
    counter("Frame details", ctx.details, nhl::SaveHudDetails);
    out.back().row.dim = !*ctx.show_fps;
    counter("1% low", ctx.low, nhl::SaveHudLow);
    out.back().row.dim = !*ctx.show_fps;
    counter("Frame time graph", ctx.graph, nhl::SaveHudGraph);
    out.back().row.dim = !*ctx.show_fps;
    choice("Position", list(mc::kCorners), *ctx.corner,
           [corner = ctx.corner](int v) { nhl::SaveHudCorner(*corner = v); });
    counter("Background box", ctx.box, nhl::SaveHudBox);
  } else if (page == kQuickSound) {
    for (int i = 0; i < nhl::volumes::kCount; ++i) {
      const auto volume = nhl::volumes::Volume(i);
      QuickSetting s;
      s.row.type = quick::Row::kLevel;
      s.row.label = nhl::volumes::Name(volume);
      s.row.level = nhl::volumes::Get(volume);
      s.row.max = nhl::volumes::kMax;
      s.step = [volume, now = s.row.level](int dir) {
        if (const int v = std::clamp(now + dir, 0, nhl::volumes::kMax); v != now) nhl::volumes::Set(volume, v, true);
      };
      out.push_back(std::move(s));
    }
  } else if (page == kQuickController) {
    // A row of values as the settings file has them; `raw` is what it says now.
    const auto saved_value = [&](const char* label, std::vector<std::string> names, std::vector<std::string> values,
                                 const std::string& raw, const char* key, std::function<void(const std::string&)> then) {
      const auto found = std::find(values.begin(), values.end(), raw);
      choice(label, std::move(names), found == values.end() ? -1 : int(found - values.begin()),
             [values, key, then](int i) {
               nhl::SaveSetting(key, values[size_t(i)]);
               nhl::pad_tuning::Reload();
               if (then) then(values[size_t(i)]);
             },
             raw + "%");
    };
    saved_value("Vibration", {"Off", "25%", "50%", "75%", "100%"}, {"0", "25", "50", "75", "100"}, saved.rumble,
                "pad_rumble", [vibrate = ctx.vibrate](const std::string& v) { vibrate(std::atoi(v.c_str())); });
    const std::vector<std::string> dead = {"", "0", "5", "10", "15", "20", "25", "30", "35", "40", "50"};
    const auto dead_names = [&](const char* game) {
      std::vector<std::string> names{game};
      for (size_t i = 1; i < dead.size(); ++i) names.push_back(dead[i] + "%");
      return names;
    };
    saved_value("Left stick dead zone", dead_names("Default (24%)"), dead, saved.dead_left, "pad_ls_deadzone", {});
    saved_value("Right stick dead zone", dead_names("Default (27%)"), dead, saved.dead_right, "pad_rs_deadzone", {});
    if (nhl::icon_passing::Allowed())
      toggle("Skill Stick with icon passing", nhl::icon_passing::Enabled(), nhl::icon_passing::SetEnabled);
    choice("Button icons", {"Automatic", "Xbox", "PlayStation"}, ps_buttons::Setting(), ps_buttons::SetSetting);
    toggle("Ignore extra controllers", saved.mute_extra, [](bool v) {
      nhl::SaveSetting("pad_mute_p2", v ? "1" : "0");
      nhl::pad_tuning::Reload();
    });
    toggle("Keyboard and mouse in menus", nhl::menu_kbm::Enabled(), nhl::menu_kbm::SetEnabled);
  }
  return out;
}

}  // namespace

bool NhlEnhancementsDialog::PlainMenu() { return !nhl::account::Available(); }

quick::Canvas NhlEnhancementsDialog::QuickCanvas(ImGuiIO& io) {
  if (!front_art_) front_art_ = std::make_shared<FrontArt>();
  front_art_->drawer = imgui_drawer();
  quick::Canvas c;
  c.d = ImGui::GetForegroundDrawList();
  c.screen = io.DisplaySize;
  // 1 at 1080 lines, times the player's menu size; never so large that the panel does not fit.
  c.q = std::min({io.DisplaySize.y / 1080.0f * float(menu_scale_) / 100.0f, io.DisplaySize.x / 1170.0f,
                  io.DisplaySize.y / 700.0f});
  c.fonts = {g_menu_font, g_menu_semibold, g_quick_regular, g_quick_bold};
  c.keyboard = g_quick_keyboard;
  c.playstation = ps_buttons::PlayStationPad();
  c.mouse = GameHasFocus() && !nhl::g_chat_typing.load(std::memory_order_relaxed);
  c.picture = [art = front_art_](ImDrawList* d, const char* icon, ImVec2 center, float size) {
    auto* image = art->get(std::string("external/ion_sports07/platform/proxy/art/") + icon + ".big");
    if (!image) return false;
    const float w = size * std::min(1.f, image->aspect) / 2, h = size * std::min(1.f, 1.f / image->aspect) / 2;
    d->AddImage(reinterpret_cast<ImTextureID>(image->texture.get()), {center.x - w, center.y - h},
                {center.x + w, center.y + h});
    return true;
  };
  return c;
}

// The Guide button or View + Menu opens and closes the menu; in an online match, where the game does not
// wait, they have to be held for half a second to open it.
void NhlEnhancementsDialog::ToggleByPad(const PadState& pad) {
  static uint32_t seen_presses = 0;
  static double hold_since = -1;
  const bool guide = (pad.buttons & kPadGuide) != 0;
  const uint32_t presses = nhl::g_view_menu_presses.load(std::memory_order_relaxed);
  const bool pressed = (guide && !prev_guide_) || presses != seen_presses;
  const bool held = guide || nhl::g_view_menu_held.load(std::memory_order_relaxed);
  prev_guide_ = guide;
  seen_presses = presses;
  const double now = ImGui::GetTime();
  bool toggle = false;
  if (pressed) {
    if (!visible_ && nhl::online::InOnlineGame() && nhl::frame_pacing::InGameplay()) hold_since = now;
    else toggle = true;
  }
  if (!held || visible_) hold_since = -1;
  if (hold_since >= 0 && now - hold_since >= 0.5) toggle = true, hold_since = -1;
  if (!toggle) return;
  visible_ = !visible_;
  if (!visible_) confirm_exit_ = false;
  REXLOG_INFO("[overlay] menu {} by the pad", visible_ ? "open" : "shut");
}

// An invite, in the menus and the hub: top right, answered by A, B or Y (Enter, Backspace, Y). It stays
// until it is answered or stands no longer; the next one follows. One put off waits in the menu.
bool NhlEnhancementsDialog::DrawPlainInvite(ImGuiIO& io, const PadState& pad) {
  static QuickPad keys;
  static uint32_t shown = 0;     // the invite on screen
  static double shown_at = 0;
  static bool armed = false;     // every button was let go since it came up
  static bool answered = false;  // waiting for the buttons to be let go
  card_shown_ = false;
  if (answered) {
    if (pad.buttons & (kPadA | kPadB | kPadY)) return true;
    answered = false;
  }
  const bool typing = nhl::g_chat_typing.load(std::memory_order_relaxed) || io.WantTextInput ||
                      nhl::online::CurrentRoomForm() != nhl::online::RoomForm::None;
  std::vector<nhl::online::ReceivedInvite> invites;
  if (!typing && !setup_open_ && MenusShown()) invites = nhl::online::ReceivedInvites();
  const auto next = std::find_if(invites.begin(), invites.end(), [](const auto& i) { return !i.later; });
  if (next == invites.end()) {
    shown = 0;
    return false;
  }
  const double now = ImGui::GetTime();
  if (next->id != shown) {
    shown = next->id;
    shown_at = now;
    armed = false;
    keys.Reset();
    REXLOG_INFO("[overlay] invite card: {} from {}", InviteKindName(next->kind), next->name);
  }
  card_shown_ = true;
  const bool league = next->kind == nhl::online::InviteKind::League;
  quick::Card card{InviteKindName(next->kind), next->name, next->league, {}};
  if (league)
    card.legends = {{quick::kAccept, "a", "Enter", "OK"}};
  else
    card.legends = {{quick::kAccept, "a", "Enter", "Accept"},
                    {quick::kDecline, "b", "Backspace", "Decline"},
                    {quick::kLater, "y", "Y", "Later"}};
  const QuickInput in = keys.Read(io, pad);
  quick::Action action = quick::DrawCard(QuickCanvas(io), card);
  // The player was pressing buttons for the game when it came up: those answer nothing.
  if (!pad.buttons) armed = true;
  if (!armed || now - shown_at < 0.7) return true;
  if (in.a) action = quick::kAccept;
  else if (in.b && !ImGui::IsKeyPressed(ImGuiKey_Escape, false)) action = league ? quick::kAccept : quick::kDecline;
  else if (in.y && !league) action = quick::kLater;
  if (action == quick::kNone) return true;
  if (action == quick::kLater) nhl::online::InviteLater(shown);
  else nhl::online::AnswerInvite(shown, action == quick::kAccept);
  shown = 0;
  answered = true;
  return true;
}

// The friend picker (InvitePickerOpen): the friends, online first; A invites, B closes.
bool NhlEnhancementsDialog::DrawPlainPicker(ImGuiIO& io, const PadState& pad) {
  static QuickPad keys;
  static quick::PanelState state;
  static int focus = 0;
  static bool closing = false;  // waiting for the button to be let go
  if (closing) {
    if (pad.buttons & (kPadA | kPadB)) return true;
    closing = false;
  }
  if (!nhl::online::InvitePickerOpen()) {
    keys.Reset();
    state = {};
    focus = 0;
    return false;
  }
  std::vector<nhl::online::InviteFriend> friends;
  const bool loaded = nhl::online::InvitePickerFriends(&friends);
  const bool session = nhl::online::HasInviteSession();
  const int count = int(friends.size());
  const QuickInput in = keys.Read(io, pad);
  constexpr int kPage = 7;
  int step = in.dy + (in.rb ? kPage : 0) - (in.lb ? kPage : 0);
  if (io.MouseWheel != 0) step = io.MouseWheel > 0 ? -1 : 1;
  focus = std::clamp(focus + step, 0, std::max(count - 1, 0));

  quick::Panel panel;
  panel.title = session ? "Invite" : "No game session";
  panel.width = 820;
  panel.height = 88 + 84 + 24 + 60 * kPage;
  for (const auto& f : friends) {
    panel.rows.push_back(FriendRow(f));
    if (!session) panel.rows.back().dim = true;
  }
  if (friends.empty()) panel.rows.push_back({quick::Row::kEmpty, loaded ? "No friends" : ""});
  if (session && count) panel.legends.push_back({quick::kAccept, "a", "Enter", "Invite"});
  panel.legends.push_back({quick::kBack, "b", "Esc", "Back"});
  const quick::Hit hit = quick::DrawPanel(QuickCanvas(io), panel, state, count ? focus : -1, io.DeltaTime);
  if (hit.over >= 0 && (io.MouseDelta.x || io.MouseDelta.y)) focus = hit.over;
  if (hit.row >= 0) focus = hit.row;
  if (in.b || hit.action == quick::kBack || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    nhl::online::CloseInvitePicker();
    closing = true;
    return true;
  }
  if ((in.a || hit.row >= 0 || hit.action == quick::kAccept) && session && focus < count && friends[focus].online)
    nhl::online::InviteToGame(friends[focus].xuid);
  return true;
}

void NhlEnhancementsDialog::DrawPlainMenu(ImGuiIO& io, const PadState& pad, bool opened) {
  static QuickPad keys;
  static quick::PanelState state;
  static int page = kQuickDisplay, focus = -1;  // the tab used last, the first time Display
  static uint64_t focus_key = 0;  // the invite or friend chosen: rows come and go
  static int quit_choice = 1;
  static bool reload = true;  // read the page's values from the settings file
  static QuickSaved saved;
  static double read_at = 0;
  static bool preset_picked = false;
  static double refreshed = 0;
  const auto close = [&] {
    visible_ = false;
    confirm_exit_ = false;
  };
  if (opened) {
    keys.Reset();
    state = {};
    focus = -1;
    confirm_exit_ = false;
    confirm_very_low_ = false;
    reload = true;
    if (!nhl::online::ReceivedInvites().empty()) page = kQuickFriends;
    REXLOG_INFO("[overlay] quick page {}", page);
  }
  if (opened || ImGui::GetTime() - refreshed > 15.0) {
    refreshed = ImGui::GetTime();
    nhl::online::RefreshFriends();
  }

  quick::Panel panel;
  panel.tabs = {"Friends", "Display", "Graphics", "Overlay", "Sound", "Controller"};
  const auto invites = nhl::online::ReceivedInvites();
  panel.badge = int(invites.size());
  std::vector<nhl::online::InviteFriend> friends;
  std::vector<QuickSetting> settings;
  std::vector<uint64_t> row_keys;  // Friends: an invite's id, or a friend's XUID (its top bits are set)
  const bool session = nhl::online::HasInviteSession();
  const bool accept_allowed = AcceptAllowed();
  if (page == kQuickFriends) {
    const auto add = [&](quick::Row row, uint64_t key = 0) {
      panel.rows.push_back(std::move(row));
      row_keys.push_back(key);
    };
    add({quick::Row::kSection, "Invites"});
    for (const auto& invite : invites) {
      quick::Row row;
      row.label = invite.name;
      row.value = InviteKindName(invite.kind);
      if (!invite.league.empty()) row.value += " \xC2\xB7 " + invite.league;
      if (invite.seconds >= 0) row.value += " \xC2\xB7 " + std::to_string(std::max(1, (invite.seconds + 59) / 60)) + " min";
      add(std::move(row), invite.id);
    }
    if (invites.empty()) add({quick::Row::kEmpty, "No invites"});
    add({quick::Row::kSection, "Online"});
    const bool loaded = nhl::online::InvitePickerFriends(&friends);
    std::erase_if(friends, [](const auto& f) { return !f.online; });
    for (const auto& f : friends) add(FriendRow(f), f.xuid);
    if (friends.empty()) add({quick::Row::kEmpty, loaded ? "Nobody online" : ""});
    for (int i = 0; i < int(row_keys.size()); ++i)  // the same one as before, wherever it is now
      if (focus_key && row_keys[size_t(i)] == focus_key) focus = i;
  } else {
    if (reload || ImGui::GetTime() - read_at > 1.0) {
      saved.Read();
      read_at = ImGui::GetTime();
      reload = false;
    }
    const auto vibrate = [this](int percent) {
      if (!rumble_) return;
      rumble_(percent);
      rumble_until_ = percent ? ImGui::GetTime() + 0.35 : 0;
    };
    settings = QuickSettings(page, {saved, &show_fps_, &show_ping_, &hud_box_, &hud_details_, &hud_low_, &hud_graph_,
                                    &hud_corner_, &menu_scale_, &confirm_very_low_, &preset_picked,
                                    set_display_mode_, display_mode_, set_window_size_, vibrate});
    for (const auto& s : settings) panel.rows.push_back(s.row);
  }

  // The chosen row: the first one that can be, or the nearest when it went away.
  const int count = int(panel.rows.size());
  const auto can = [&](int i) { return i >= 0 && i < count && panel.rows[size_t(i)].Focusable(); };
  if (!can(focus)) {
    int best = -1;
    for (int i = 0; i < count; ++i)
      if (can(i) && (best < 0 || std::abs(i - focus) < std::abs(best - focus))) best = i;
    focus = best;
  }
  QuickInput in = keys.Read(io, pad);
  const bool asking = confirm_exit_ || confirm_very_low_;
  if (!asking) {
    int step = in.dy;
    if (io.MouseWheel != 0) step = io.MouseWheel > 0 ? -1 : 1;
    for (int i = focus + step; step && i >= 0 && i < count; i += step)
      if (can(i)) {
        focus = i;
        break;
      }
  }

  const uint64_t key = page == kQuickFriends && can(focus) ? row_keys[size_t(focus)] : 0;
  const auto invite = std::find_if(invites.begin(), invites.end(), [&](const auto& i) { return i.id == key; });
  const auto who = std::find_if(friends.begin(), friends.end(), [&](const auto& f) { return f.xuid == key; });
  const bool league = invite != invites.end() && invite->kind == nhl::online::InviteKind::League;
  if (page != kQuickFriends) {
    panel.legends.push_back({quick::kChange, "a", "Enter", "Change"});
  } else if (invite != invites.end()) {
    if (league || accept_allowed) panel.legends.push_back({quick::kAccept, "a", "Enter", league ? "OK" : "Accept"});
    if (!league) panel.legends.push_back({quick::kDecline, "x", "X", "Decline"});
  } else if (who != friends.end() && session) {
    panel.legends.push_back({quick::kAccept, "a", "Enter", "Invite"});
  }
  panel.legends.push_back({quick::kBack, "b", "Esc", "Back"});
  panel.legends.push_back({quick::kQuit, "y", "Y", "Quit game"});
  panel.tab = page;
  if (confirm_exit_) panel.question = "Quit game?", panel.yes = "Quit";
  else if (confirm_very_low_) panel.question = nhl::menu_choices::kVeryLowQuestion, panel.yes = "Use Very Low";
  panel.choice = quit_choice;
  const quick::Hit hit = quick::DrawPanel(QuickCanvas(io), panel, state, focus, io.DeltaTime);

  const auto quit = [&] {
    nhl::g_block_guest_input.store(false, std::memory_order_relaxed);
    if (on_exit_) on_exit_();
  };
  if (asking) {
    if (in.dx) quit_choice = in.dx < 0 ? 0 : 1;
    const bool yes = hit.answer == 0 || (in.a && quit_choice == 0);
    if (!yes && hit.answer != 1 && !in.a && !in.b) return;
    if (yes && confirm_exit_) return quit();
    if (yes) {
      preset_picked = true;
      ApplyGraphicsPreset(nhl::kGraphicsPresets[nhl::kPresetVeryLow]);
      reload = true;
    }
    confirm_exit_ = confirm_very_low_ = false;
    return;
  }
  if (in.b || hit.action == quick::kBack || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) return close();
  if (in.y || hit.action == quick::kQuit) {
    confirm_exit_ = true;
    quit_choice = 1;
    return;
  }
  int turn = hit.tab;
  if (in.lb || hit.action == quick::kPageLeft) turn = std::max(page - 1, 0);
  if (in.rb || hit.action == quick::kPageRight) turn = std::min(page + 1, int(kQuickPages) - 1);
  if (turn >= 0 && turn != page) {
    page = turn;
    reload = true;
    focus = -1;
    focus_key = 0;
    state = {};
    REXLOG_INFO("[overlay] quick page {}", page);
    return;
  }
  if (hit.over >= 0 && (io.MouseDelta.x || io.MouseDelta.y)) focus = hit.over;
  focus_key = page == kQuickFriends && can(focus) ? row_keys[size_t(focus)] : 0;
  if (page != kQuickFriends) {
    int dir = in.dx;
    if (hit.row >= 0) focus = hit.row, dir = hit.dir;
    if (can(focus) && (in.a || hit.action == quick::kChange) && panel.rows[size_t(focus)].type == quick::Row::kChoice) dir = 1;
    if (dir && can(focus)) {
      settings[size_t(focus)].step(dir);
      reload = true;
      if (confirm_very_low_) quit_choice = 1;
    }
    return;
  }
  const bool a = in.a || hit.action == quick::kAccept;  // a click on a row only chooses it
  if (invite != invites.end()) {
    if (a && (league || accept_allowed)) {
      nhl::online::AnswerInvite(invite->id, true);
      if (!league) close();  // the game goes to the inviter's
    } else if (!league && (in.x || hit.action == quick::kDecline)) {
      nhl::online::AnswerInvite(invite->id, false);
    }
  } else if (who != friends.end() && session && a) {
    nhl::online::InviteToGame(who->xuid);
  }
}
