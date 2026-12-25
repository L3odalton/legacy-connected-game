#pragma once
// Xbox or PlayStation pictures wherever a controller's buttons are drawn: the kind of the pad the
// player used last, or what the setting "Button icons" says (ps_buttons.cpp).
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace nhl::ps_buttons {

// PlayStation pictures are due now. Cheap: ask every frame.
bool PlayStationPad();

// A line of prompts with the PlayStation names of the buttons it names. Our own lines only: a name
// stands at the start or after two spaces, and two spaces follow it ("LB/RB  Camera     Y  Next Player").
std::string PlayStationWords(std::string_view line);
inline std::string Words(std::string_view line) { return PlayStationPad() ? PlayStationWords(line) : std::string(line); }

// The setting (button_icons in the settings file). Acts at once, on open screens too.
enum Icons { kAutomatic, kXbox, kPlayStation };
int Setting();
void SetSetting(int icons);  // saves it

// Follows the pads from now on. Called once the game's input and memory exist, Stop before they go.
void Start();
void Stop();

// The bytes to serve for the game file at `path` (the loose tree's path, backslashes) whose
// copy on disk is `host`, or nullptr to serve it as it is.
std::shared_ptr<const std::vector<uint8_t>> Serve(std::string_view path, const std::filesystem::path &host);

}  // namespace nhl::ps_buttons
