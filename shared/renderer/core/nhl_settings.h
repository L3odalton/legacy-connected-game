// Persisted enhancement settings — a tiny key=value file next to the exe so the
// overlay's choices survive a restart. Restart-required cvars (supersampling,
// fullscreen, monitor) are read at launch in OnPreSetup and rewritten whenever
// the overlay changes them.
//
// Kept header-only + dependency-light so both the app (OnPreSetup, reads) and the
// overlay TU (writes) can use it. Writes are read-modify-write over the whole
// file so unrelated keys are preserved (a blind truncate would drop them).

#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifndef __APPLE__
#include <rex/filesystem.h>  // rex::filesystem::GetExecutableFolder
#endif

namespace nhl {

inline std::filesystem::path SettingsPath() {
#ifdef __APPLE__
  // The Mac wrapper keeps graphics preferences outside individual online saves.
  if (const char* root = std::getenv("RINKSIDE_SETTINGS_ROOT"); root && *root)
    return std::filesystem::path(root) / "nhl_enhancements.ini";
  return std::filesystem::current_path() / "nhl_enhancements.ini";
#else
  return rex::filesystem::GetExecutableFolder() / "nhl_enhancements.ini";
#endif
}

// Several settings at once on this thread: while one of these lives, the Load* read the
// file as it was, and the Save* are collected and written together at its end. Each of
// them opens the file for itself otherwise.
class SettingsBatch {
 public:
  using Map = std::map<std::string, std::string>;
  SettingsBatch();
  ~SettingsBatch();
  SettingsBatch(const SettingsBatch&) = delete;
  SettingsBatch& operator=(const SettingsBatch&) = delete;
  static SettingsBatch*& Current() {
    static thread_local SettingsBatch* current = nullptr;
    return current;
  }
  Map values, changes;

 private:
  SettingsBatch* outer_;
};

// One at a time in this process: the F1 menu saves on the UI thread, the volumes on the game's.
inline std::mutex& SettingsFileMutex() {
  static std::mutex mutex;
  return mutex;
}

// Tries again for a moment: the launcher, or a virus scanner, holds the file.
template <typename F>
bool RetrySettingsFile(F&& once) {
  for (int left = 10; !once(); std::this_thread::sleep_for(std::chrono::milliseconds(5))) {
    if (--left == 0) return false;
  }
  return true;
}

// The whole ini as key->value (last value wins on dupes), true without a file. False: it is
// there and can't be read. The caller holds SettingsFileMutex().
inline bool ReadSettingsFile(const std::filesystem::path& path, std::map<std::string, std::string>& kv) {
  kv.clear();
  std::ifstream f(path);
  if (!f) {
    std::error_code ec;
    return std::filesystem::status(path, ec).type() == std::filesystem::file_type::not_found;
  }
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();  // a file saved with Windows line ends
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    kv[line.substr(0, eq)] = line.substr(eq + 1);
  }
  return !f.bad();
}

inline std::map<std::string, std::string> LoadSettings() {
  if (const SettingsBatch* batch = SettingsBatch::Current()) return batch->values;
  std::map<std::string, std::string> kv;
  std::lock_guard lock(SettingsFileMutex());
  RetrySettingsFile([&] { return ReadSettingsFile(SettingsPath(), kv); });
  return kv;
}

// Upsert keys, preserving every other key already in the file. Written to a
// temporary file and renamed over the ini, so a crash never leaves it empty.
// False: not saved, the file is as it was.
inline bool SaveSettings(const std::map<std::string, std::string>& changes) {
  const std::filesystem::path path = SettingsPath();
  std::lock_guard lock(SettingsFileMutex());
  // A file that can't be read would look empty and the save would drop every other key.
  std::map<std::string, std::string> kv;
  if (!RetrySettingsFile([&] { return ReadSettingsFile(path, kv); })) return false;
  // A line break in a value (a player's name in the mute list) would start a new key.
  const auto one_line = [](std::string s) {
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == '\r' || c == '\n'; }), s.end());
    return s;
  };
  for (const auto& [key, value] : changes) kv[one_line(key)] = one_line(value);
  // A name of its own for each running copy of the game: they can share the folder.
  static const std::string suffix = "." + std::to_string(std::random_device{}()) + ".tmp";
  std::filesystem::path tmp = path;
  tmp += suffix;
  std::error_code ec;
  {
    std::ofstream f(tmp, std::ios::trunc);
    if (!f) return false;
    for (const auto& [k, v] : kv) f << k << "=" << v << "\n";
    f.close();
    if (!f) {
      std::filesystem::remove(tmp, ec);
      return false;
    }
  }
  // Fails while someone else has the ini open.
  if (RetrySettingsFile([&] { std::filesystem::rename(tmp, path, ec); return !ec; })) return true;
  std::filesystem::remove(tmp, ec);
  return false;
}

inline void SaveSetting(const std::string& key, const std::string& value) {
  if (SettingsBatch* batch = SettingsBatch::Current()) {
    batch->values[key] = batch->changes[key] = value;
    return;
  }
  SaveSettings({{key, value}});
}

inline SettingsBatch::SettingsBatch() : values(LoadSettings()), outer_(Current()) { Current() = this; }
inline SettingsBatch::~SettingsBatch() {
  Current() = outer_;
  if (outer_) {
    for (const auto& [key, value] : changes) SaveSetting(key, value);
  } else if (!changes.empty()) {
    SaveSettings(changes);
  }
}

// Typed helpers. Each clamps/validates and returns `fallback` if absent/invalid.
inline int LoadInt(const std::string& key, int fallback, int lo, int hi) {
  const auto kv = LoadSettings();
  const auto it = kv.find(key);
  if (it == kv.end()) return fallback;
  try {
    const int v = std::stoi(it->second);
    if (v >= lo && v <= hi) return v;
  } catch (...) {
  }
  return fallback;
}

inline bool LoadBool(const std::string& key, bool fallback) {
  const auto kv = LoadSettings();
  const auto it = kv.find(key);
  if (it == kv.end()) return fallback;
  return it->second == "1" || it->second == "true";
}

inline std::string LoadString(const std::string& key, const std::string& fallback) {
  const auto kv = LoadSettings();
  const auto it = kv.find(key);
  return it == kv.end() ? fallback : it->second;
}

inline double LoadDouble(const std::string& key, double fallback) {
  const auto kv = LoadSettings();
  const auto it = kv.find(key);
  if (it == kv.end()) return fallback;
  try {
    return std::stod(it->second);
  } catch (...) {
    return fallback;
  }
}

// --- Named settings ---------------------------------------------------------

// Supersampling scale (internal-resolution multiplier), 1..3 (3 = 3840x2160).
// 3x needs a sparse 4.5 GB resolve buffer; the SDK goes down to 2x by itself on a
// GPU that can't create it ("[scale]" in the log). 4x is untested and takes about
// 1.8x the video memory of 3x, so it stays behind NHL_VK_SS_ALLOW_UNSAFE.
inline constexpr int kMaxSupersampling = 3;
inline int LoadSupersampling(int fallback) {
  return LoadInt("supersampling", fallback, 1, kMaxSupersampling);
}
inline void SaveSupersampling(int v) {
  if (v < 1) v = 1;
  if (v > kMaxSupersampling) v = kMaxSupersampling;
  SaveSetting("supersampling", std::to_string(v));
}

// 1080p render (1.5x, SDK cvar draw_resolution_scale_1_5x): wins over
// supersampling. Saved as its own key with supersampling=1, so an older build
// that doesn't know it draws at 720p rather than 1440p.
inline bool LoadRender1080p(bool fallback) { return LoadBool("render_1080p", fallback); }
inline void SaveRender1080p(bool v) { SaveSetting("render_1080p", v ? "1" : "0"); }

// Discord Rich Presence (online/client/social/discord_presence.h): your Discord profile shows the mode,
// the score and the clock. On by default; read once at launch.
inline bool LoadDiscordPresence() { return LoadBool("discord_presence", true); }
inline void SaveDiscordPresence(bool v) { SaveSetting("discord_presence", v ? "1" : "0"); }

// Render resolution choice shared by the overlay and the launchers:
// 0 = 720p (console), 1 = 1080p (1.5x), 2 = 1440p (2x supersampling), 3 = 2160p (3x).
inline int LoadRenderResolutionIndex() {
  if (LoadRender1080p(false)) return 1;
  const int scale = LoadSupersampling(1);
  return scale >= 2 ? scale : 0;
}
inline void SaveRenderResolutionIndex(int index) {
  SaveRender1080p(index == 1);
  SaveSupersampling(index >= 2 ? index : 1);
}

// Soften shadows: restore bilinear filtering on the guest's depth/shadow maps
// (SDK `shadow_filter_linear` cvar). Hot-reloadable (read per-draw in the texture
// cache), but persisted so the overlay choice survives a relaunch and is applied
// at launch in OnPreSetup. Default on (shared/app/nhllegacy_app.h).
inline bool LoadShadowFilterLinear(bool fallback) {
  return LoadBool("shadow_filter_linear", fallback);
}
inline void SaveShadowFilterLinear(bool v) {
  SaveSetting("shadow_filter_linear", v ? "1" : "0");
}

// Anisotropic texture filtering (SDK `anisotropic_override`: 0 off, 1..5 =
// 1x..16x). Hot-reloadable; persisted and applied at launch in OnPreSetup.
// Default 16x: the broadcast camera sees the ice and boards at grazing angles.
inline int LoadAnisotropic(int fallback) { return LoadInt("anisotropic", fallback, 0, 5); }
inline void SaveAnisotropic(int v) { SaveSetting("anisotropic", std::to_string(v)); }

// Size of the 3D scene in percent of the 720p render, brought to full size under the
// HUD (SDK `scene_resolution_percent`). Below 100 also `skip_unread_resolves`. Live.
inline int LoadSceneResolution(int fallback) { return LoadInt("scene_resolution", fallback, 50, 100); }
inline void SaveSceneResolution(int v) { SaveSetting("scene_resolution", std::to_string(v)); }

// The console's 2x MSAA of the 3D scene (SDK `scene_msaa`, 720p render only). Live.
inline bool LoadSceneMsaa(bool fallback) { return LoadBool("scene_msaa", fallback); }
inline void SaveSceneMsaa(bool v) { SaveSetting("scene_msaa", v ? "1" : "0"); }

// Anti-aliasing of the 3D scene: SMAA in place of the game's own FXAA pass (SDK
// `scene_anti_aliasing`), or neither (SDK `skip_guest_fxaa`). HUD and menus are never
// filtered. Live. Not the key `fxaa` of older builds: that was one more filter over the
// whole picture, and its "off" left the game's own on, so it says nothing about this one.
inline bool LoadSceneAa(bool fallback) { return LoadBool("scene_aa", fallback); }
inline void SaveSceneAa(bool v) { SaveSetting("scene_aa", v ? "1" : "0"); }

// Performance mode crowd (shared/performance/perf_mode.h): 0 full, 1 empty seats, 2 off. Live.
inline int LoadCrowdMode(int fallback) { return LoadInt("crowd", fallback, 0, 2); }
inline void SaveCrowdMode(int v) { SaveSetting("crowd", std::to_string(v)); }
// Performance mode hidden items, bits of nhl::perf::kHide*. Live.
inline uint32_t LoadPerfHide(uint32_t fallback) { return uint32_t(LoadInt("perf_hide", int(fallback), 0, 0xFFFF)); }
inline void SavePerfHide(uint32_t v) { SaveSetting("perf_hide", std::to_string(v)); }
// Two referees and two linesmen (nhl::perf::kHideExtraOfficials). Off unless chosen. Its own key, not a
// perf_hide bit: v0.33.15 had it on by default, so a clear bit there does not mean the player chose it.
inline bool LoadFourOfficials() { return LoadBool("four_officials", false); }
inline void SaveFourOfficials(bool v) { SaveSetting("four_officials", v ? "1" : "0"); }

// Player models (shared/performance/player_models.h): 0 the game's choice by scene, 1 simple
// everywhere, 2 detailed everywhere. The ambient occlusion and the self shadows of players:
// 0 the game's choice (close-ups only), 1 off, 2 on in play too. Live.
inline int LoadPlayerModels() { return LoadInt("player_models", 0, 0, 2); }
inline void SavePlayerModels(int v) { SaveSetting("player_models", std::to_string(v)); }
inline int LoadPlayerSsao() { return LoadInt("player_ssao", 0, 0, 2); }
inline void SavePlayerSsao(int v) { SaveSetting("player_ssao", std::to_string(v)); }
inline int LoadPlayerSelfShadows() { return LoadInt("player_self_shadows", 0, 0, 2); }
inline void SavePlayerSelfShadows(int v) { SaveSetting("player_self_shadows", std::to_string(v)); }

// Shadow softness: extra depth-domain blur passes on guest depth/shadow maps
// (SDK `shadow_softness` cvar), 0..4. 0 = off. Hot-reloadable; persisted.
inline int LoadShadowSoftness(int fallback) {
  return LoadInt("shadow_softness", fallback, 0, 4);
}
inline void SaveShadowSoftness(int v) {
  if (v < 0) v = 0;
  if (v > 4) v = 4;
  SaveSetting("shadow_softness", std::to_string(v));
}

// Window size in windowed mode (SDK window_width/height cvars; the guest still
// renders 1280x720 x supersampling and is scaled to the window). Set from the
// launcher. Restart-required.
inline int LoadWindowWidth(int fallback) { return LoadInt("window_width", fallback, 640, 7680); }
inline int LoadWindowHeight(int fallback) { return LoadInt("window_height", fallback, 360, 4320); }
inline void SaveWindowSize(int w, int h) {
  SaveSetting("window_width", std::to_string(w));
  SaveSetting("window_height", std::to_string(h));
}

// Borderless-fullscreen vs windowed (the SDK's "fullscreen" cvar is borderless).
inline bool LoadFullscreen(bool fallback) { return LoadBool("fullscreen", fallback); }
inline void SaveFullscreen(bool v) { SaveSetting("fullscreen", v ? "1" : "0"); }

// Display mode: windowed, borderless (a window covering the monitor) or fullscreen
// (the same window, exclusive while in front: rex::ui::vulkan::SetFullscreenExclusive).
// Settings from before there were three take "fullscreen" (borderless when on).
enum DisplayMode { kWindowed = 0, kBorderless = 1, kExclusiveFullscreen = 2 };
inline int LoadDisplayMode(int fallback) {
  const int mode = LoadInt("display_mode", -1, -1, 2);
  if (mode >= 0) return mode;
  return LoadFullscreen(fallback != kWindowed) ? kBorderless : kWindowed;
}
inline void SaveDisplayMode(int mode) {
  SaveSetting("display_mode", std::to_string(mode));
  SaveFullscreen(mode != kWindowed);
}
// The fullscreen kind F11 goes to from windowed (the last one used).
inline int LoadFullscreenKind() { return LoadInt("fullscreen_kind", kBorderless, kBorderless, kExclusiveFullscreen); }
inline void SaveFullscreenKind(int mode) { SaveSetting("fullscreen_kind", std::to_string(mode)); }

// On-screen FPS counter (overlay corner readout, F2 toggles).
inline bool LoadShowFps(bool fallback) { return LoadBool("show_fps", fallback); }
inline void SaveShowFps(bool v) { SaveSetting("show_fps", v ? "1" : "0"); }
// The counter's other options (F1 > Graphics > On-screen counter): the ping to
// the server under the FPS, which corner it sits in, a box behind it, and the
// extra frame-time and draw-call figures.
enum HudCorner { kHudTopLeft = 0, kHudTopRight = 1, kHudBottomLeft = 2, kHudBottomRight = 3 };
inline bool LoadShowPing() { return LoadBool("show_ping", false); }
inline void SaveShowPing(bool v) { SaveSetting("show_ping", v ? "1" : "0"); }
inline int LoadHudCorner() { return LoadInt("hud_corner", kHudTopRight, kHudTopLeft, kHudBottomRight); }
inline void SaveHudCorner(int v) { SaveSetting("hud_corner", std::to_string(v)); }
inline bool LoadHudBox() { return LoadBool("hud_box", false); }
inline void SaveHudBox(bool v) { SaveSetting("hud_box", v ? "1" : "0"); }
inline bool LoadHudDetails() { return LoadBool("hud_details", false); }
inline void SaveHudDetails(bool v) { SaveSetting("hud_details", v ? "1" : "0"); }
inline bool LoadHudLow() { return LoadBool("hud_low", false); }
inline void SaveHudLow(bool v) { SaveSetting("hud_low", v ? "1" : "0"); }
inline bool LoadHudGraph() { return LoadBool("hud_graph", false); }
inline void SaveHudGraph(bool v) { SaveSetting("hud_graph", v ? "1" : "0"); }

// The card over a player who scores in EASHL (online/client/ui/nhl_scorer_banner.cpp).
inline bool LoadGoalCards() { return LoadBool("goal_cards", true); }
inline void SaveGoalCards(bool v) { SaveSetting("goal_cards", v ? "1" : "0"); }

// The F1 menu's look, as on the launcher and the website: 0 light, 1 dark,
// 2 the system's (Windows' app theme).
enum MenuTheme { kMenuLight = 0, kMenuDark = 1, kMenuSystem = 2 };
inline int LoadMenuTheme() {
  const std::string v = LoadString("menu_theme", "light");
  return v == "dark" ? kMenuDark : v == "system" ? kMenuSystem : kMenuLight;
}
inline void SaveMenuTheme(int theme) {
  SaveSetting("menu_theme", theme == kMenuDark ? "dark" : theme == kMenuSystem ? "system" : "light");
}

// The chat box's look (online/client/ui/nhl_chat_overlay.cpp): 0 dark glass, 1 light
// glass, 2 the F1 menu's theme; and its size in percent of the normal one.
enum ChatTheme { kChatDark = 0, kChatLight = 1, kChatLikeMenu = 2 };
inline int LoadChatTheme() {
  const std::string v = LoadString("chat_theme", "dark");
  return v == "light" ? kChatLight : v == "menu" ? kChatLikeMenu : kChatDark;
}
inline void SaveChatTheme(int theme) {
  SaveSetting("chat_theme", theme == kChatLight ? "light" : theme == kChatLikeMenu ? "menu" : "dark");
}
inline int LoadChatScale() { return LoadInt("chat_scale", 100, 60, 160); }
// How solid the chat's glass is, percent (faint by default: the text has a shadow).
inline int LoadChatOpacity() { return LoadInt("chat_opacity", 30, 10, 100); }
inline void SaveChatOpacity(int percent) { SaveSetting("chat_opacity", std::to_string(percent)); }
inline void SaveChatScale(int percent) { SaveSetting("chat_scale", std::to_string(percent)); }

// The F1 menu's size, in percent of its normal size for the window (text,
// controls and the panel all scale): smaller on big screens, larger to read.
inline int LoadMenuScale() { return LoadInt("menu_scale", 100, 60, 160); }
inline void SaveMenuScale(int percent) { SaveSetting("menu_scale", std::to_string(percent)); }

// Where the F1 menu sits once the player has dragged or resized it: its centre
// and size as fractions of the screen (so a new resolution keeps the spot).
// Stored in 1/10000ths; -1 = centred at the normal size.
inline void LoadMenuPlace(float out[4]) {
  static const char* const kKeys[] = {"menu_x", "menu_y", "menu_w", "menu_h"};
  for (int i = 0; i < 4; ++i) {
    const int v = LoadInt(kKeys[i], -1, -1, 10000);
    out[i] = v < 0 ? -1.0f : float(v) / 10000.0f;
  }
}
inline void SaveMenuPlace(const float place[4]) {
  static const char* const kKeys[] = {"menu_x", "menu_y", "menu_w", "menu_h"};
  for (int i = 0; i < 4; ++i) {
    SaveSetting(kKeys[i], std::to_string(place[i] < 0 ? -1 : int(place[i] * 10000.0f + 0.5f)));
  }
}

// V-Sync (SDK `vsync` cvar). Restart-required; persist so it survives a relaunch.
// Pass the SDK default as `fallback` so an absent key leaves the default intact.
inline bool LoadVsync(bool fallback) { return LoadBool("vsync", fallback); }
inline void SaveVsync(bool v) { SaveSetting("vsync", v ? "1" : "0"); }

// Frame-rate cap (shared/performance/frame_pacing.cpp): 0 = the game's own pacing, -1 = uncapped,
// otherwise frames per second. Restart-required (the guest vblank rate is read
// once at GPU setup). Uncapped unless chosen otherwise.
constexpr int kDefaultFpsCap = -1;
inline int LoadFpsCap(int fallback) { return LoadInt("fps_cap", fallback, -1, 500); }
inline void SaveFpsCap(int v) { SaveSetting("fps_cap", std::to_string(v)); }
// What the Frame rate row offers, here and in the launcher (its graphics.cpp): 0 is the game's own
// 30 / 60, -1 no cap. The display's own rate is added when the list doesn't have it; Windows may
// say it one too low (59 for 59.94). Any other value in the file is shown, and kept.
inline std::vector<int> FpsCapChoices(int refresh_hz) {
  std::vector<int> caps = {0, 30, 40, 60, 90, 120, 144, 165, 240, -1};
  if (refresh_hz < 24 || refresh_hz > 500) return caps;
  for (const int cap : caps) {
    if (cap > 0 && std::abs(cap - refresh_hz) <= 1) return caps;
  }
  caps.insert(std::find_if(caps.begin() + 1, caps.end(), [&](int cap) { return cap < 0 || cap > refresh_hz; }),
              refresh_hz);
  return caps;
}
inline std::string FpsCapName(int cap) {
  return cap == 0 ? "Game default (30 / 60)" : cap < 0 ? "Uncapped" : std::to_string(cap) + " fps";
}

// Monitor index: 0 = default (current), 1.. = a specific display.
inline int LoadMonitor(int fallback) { return LoadInt("monitor", fallback, 0, 16); }
inline void SaveMonitor(int v) {
  if (v < 0) v = 0;
  if (v > 16) v = 16;
  SaveSetting("monitor", std::to_string(v));
}

// FidelityFX present-time effect: bilinear | cas | fsr (FSR 1). The SDK also takes
// fsr2 and fsr3, which don't work and are not offered. Persisted so the
// restart-required SDK cvar can be re-applied at launch in OnPreSetup.
inline std::string LoadFfxEffect(const std::string& fallback) {
  return LoadString("ffx_effect", fallback);
}
inline void SaveFfxEffect(const std::string& v) { SaveSetting("ffx_effect", v); }

inline double LoadFfxCasSharpness(double fallback) {
  return LoadDouble("ffx_cas_sharpness", fallback);
}
inline void SaveFfxCasSharpness(double v) {
  SaveSetting("ffx_cas_sharpness", std::to_string(v));
}

inline double LoadFfxFsrSharpness(double fallback) {
  return LoadDouble("ffx_fsr_sharpness", fallback);
}
inline void SaveFfxFsrSharpness(double v) {
  SaveSetting("ffx_fsr_sharpness", std::to_string(v));
}

// Sharpness as the overlay and the launcher show it: one value in percent for both
// filters, saved in both keys. FSR's key counts the other way (stops of reduction,
// 0 = sharpest .. 2 = softest), and FSR sharpens with CAS and its key whenever the
// picture is not enlarged. A key that isn't saved counts as the SDK's default.
inline constexpr int kDefaultFfxSharpness = 50;  // when a filter is picked for the first time
inline bool HasFfxSharpness() {
  const auto kv = LoadSettings();
  return kv.count("ffx_cas_sharpness") && kv.count("ffx_fsr_sharpness");
}
inline int LoadFfxSharpnessPercent(const std::string& effect) {
  const double v = effect == "cas" ? LoadFfxCasSharpness(0.0) : 1.0 - LoadFfxFsrSharpness(0.2) / 2.0;
  return int(std::lround(std::min(1.0, std::max(0.0, v)) * 100.0));
}
inline void SaveFfxSharpnessPercent(int percent) {
  percent = std::clamp(percent, 0, 100);
  SaveFfxCasSharpness(percent / 100.0);
  SaveFfxFsrSharpness((100 - percent) / 50.0);
}

// Color-grade post-process (SDK present_grade_* cvars). Hot-reloadable, but
// persisted so the overlay's look survives a relaunch (re-applied in OnPreSetup).
inline bool LoadGradeEnable(bool fallback) { return LoadBool("grade_enable", fallback); }
inline void SaveGradeEnable(bool v) { SaveSetting("grade_enable", v ? "1" : "0"); }

inline double LoadGradeExposure(double f) { return LoadDouble("grade_exposure", f); }
inline void SaveGradeExposure(double v) { SaveSetting("grade_exposure", std::to_string(v)); }

inline double LoadGradeContrast(double f) { return LoadDouble("grade_contrast", f); }
inline void SaveGradeContrast(double v) { SaveSetting("grade_contrast", std::to_string(v)); }

inline double LoadGradeSaturation(double f) { return LoadDouble("grade_saturation", f); }
inline void SaveGradeSaturation(double v) { SaveSetting("grade_saturation", std::to_string(v)); }

inline double LoadGradeBrightness(double f) { return LoadDouble("grade_brightness", f); }
inline void SaveGradeBrightness(double v) { SaveSetting("grade_brightness", std::to_string(v)); }

inline double LoadGradeTemperature(double f) { return LoadDouble("grade_temperature", f); }
inline void SaveGradeTemperature(double v) { SaveSetting("grade_temperature", std::to_string(v)); }

inline double LoadGradeTint(double f) { return LoadDouble("grade_tint", f); }
inline void SaveGradeTint(double v) { SaveSetting("grade_tint", std::to_string(v)); }

inline double LoadGradeTonemap(double f) { return LoadDouble("grade_tonemap", f); }
inline void SaveGradeTonemap(double v) { SaveSetting("grade_tonemap", std::to_string(v)); }

// Graphics preset: one choice that sets the settings below. Nothing is saved for the
// preset itself; it shows as whatever the settings are, kPresetCustom for any mix.
// The crowd, the hidden items, the players, the scene, its anti-aliasing and the texture filtering change live, the rest on restart.
// Best picture first; the overlay lists them in this order.
enum GraphicsPreset { kPresetHigh = 0, kPresetDefault, kPresetLow, kPresetVeryLow, kPresetCustom };
struct GraphicsPresetValues {
  int render_resolution;  // LoadRenderResolutionIndex
  const char* ffx_effect;
  bool scene_aa;
  int shadow_softness;
  int anisotropic;
  int crowd;
  uint32_t perf_hide;
  int fps_cap;
  int scene_resolution;
  bool scene_msaa;
  int player_models;
  int player_ssao;
  int player_self_shadows;
  bool operator==(const GraphicsPresetValues& o) const {
    return render_resolution == o.render_resolution && std::string(ffx_effect) == o.ffx_effect &&
           scene_aa == o.scene_aa && shadow_softness == o.shadow_softness && anisotropic == o.anisotropic &&
           crowd == o.crowd && perf_hide == o.perf_hide && fps_cap == o.fps_cap &&
           scene_resolution == o.scene_resolution && scene_msaa == o.scene_msaa &&
           player_models == o.player_models && player_ssao == o.player_ssao &&
           player_self_shadows == o.player_self_shadows;
  }
};
inline constexpr GraphicsPresetValues kGraphicsPresets[] = {
    // High: Default drawn at 1440p. scene_resolution and scene_msaa act only at 720p.
    {2, "bilinear", true, 0, 5, 0, 0, kDefaultFpsCap, 100, true, 0, 0, 0},
    {0, "bilinear", true, 0, 5, 0, 0, kDefaultFpsCap, 100, true, 0, 0, 0},
    // Low gives up only what measurably buys frame rate on an integrated GPU: the scene has
    // one sample instead of two, and SMAA smooths it as in Default; close-ups go without the
    // players' ambient occlusion and self shadows. The rest gains too little, or costs too
    // much of the picture (measured: renderer.md 3.2.1, 3.5).
    {0, "bilinear", true, 0, 5, 0, 0, kDefaultFpsCap, 100, false, 0, 1, 1},
    // Very Low: Low, the 3D scene at 75 %, no ice reflections, glass reflections or particles
    // (nhl::perf::kHide*, 2 + 4 + 64), and the simple player models in close-ups, which have
    // generic faces. The overlay asks before it sets this one.
    {0, "bilinear", true, 0, 5, 0, 70, kDefaultFpsCap, 75, false, 1, 1, 1},
};
static_assert(sizeof(kGraphicsPresets) / sizeof(kGraphicsPresets[0]) == kPresetCustom);
inline GraphicsPreset LoadGraphicsPreset() {
  const SettingsBatch batch;
  const std::string effect = LoadFfxEffect("bilinear");
  const GraphicsPresetValues now = {LoadRenderResolutionIndex(), effect.c_str(), LoadSceneAa(true),
                                    LoadShadowSoftness(0), LoadAnisotropic(5), LoadCrowdMode(0),
                                    LoadPerfHide(0), LoadFpsCap(kDefaultFpsCap),
                                    LoadSceneResolution(100), LoadSceneMsaa(true),
                                    LoadPlayerModels(), LoadPlayerSsao(), LoadPlayerSelfShadows()};
  for (int i = 0; i < kPresetCustom; ++i) {
    if (now == kGraphicsPresets[i]) return GraphicsPreset(i);
  }
  return kPresetCustom;
}
inline void SaveGraphicsPreset(const GraphicsPresetValues& v) {
  const SettingsBatch batch;
  SaveRenderResolutionIndex(v.render_resolution);
  SaveFfxEffect(v.ffx_effect);
  SaveSceneAa(v.scene_aa);
  SaveShadowSoftness(v.shadow_softness);
  SaveAnisotropic(v.anisotropic);
  SaveCrowdMode(v.crowd);
  SavePerfHide(v.perf_hide);
  SaveFpsCap(v.fps_cap);
  SaveSceneResolution(v.scene_resolution);
  SaveSceneMsaa(v.scene_msaa);
  SavePlayerModels(v.player_models);
  SavePlayerSsao(v.player_ssao);
  SavePlayerSelfShadows(v.player_self_shadows);
}

}  // namespace nhl
