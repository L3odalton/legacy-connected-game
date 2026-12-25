// What the settings rows of both F1 menus offer (nhl_overlay.cpp, nhl_quick_menu.inc), in the order and
// with the names the launcher shows.
#pragma once

namespace nhl::menu_choices {

// What the game draws in: `render` is the saved index (LoadRenderResolutionIndex), `scene` the percent of
// the 720p render the 3D scene has.
struct Resolution {
  const char* name;
  int render, scene;
};
inline constexpr Resolution kResolutions[] = {{"360p", 0, 50},   {"480p", 0, 67},   {"540p", 0, 75}, {"720p", 0, 100},
                                              {"1080p", 1, 100}, {"1440p", 2, 100}, {"4K", 3, 100}};
inline constexpr const char* kEffects[] = {"bilinear", "fsr", "cas"};
inline constexpr const char* kEffectNames[] = {"Bilinear", "FSR 1", "CAS"};
inline constexpr const char* kAa[] = {"Off", "SMAA"};
inline constexpr const char* kModels[] = {"Original", "Simple", "Detailed"};
inline constexpr const char* kPass[] = {"Original", "Off", "On"};
inline constexpr const char* kCrowd[] = {"Full", "Empty seats", "Off"};
inline constexpr const char* kCorners[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
inline constexpr const char* kVeryLowQuestion =
    "Very Low lowers the 3D resolution and edge smoothing, turns off reflections and particles, and shows "
    "simpler players in close-ups.";

}  // namespace nhl::menu_choices
