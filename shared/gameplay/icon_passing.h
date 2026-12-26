#pragma once
// Icon passing: hold RT with the puck, and each teammate shows a button; pressing it passes to him.
// The button held down is a saucer pass. Skill Stick only (the other schemes pass with these buttons),
// against anybody. How it is wired into the game: icon_passing.cpp.
//
// Every copy of an online match decides from the simulated pad alone. The player's own setting
// travels as kFlag in the pad's D-pad byte, whose upper half is empty.
//
// What can go wrong, and what tools/tests/test_icon_passing.cpp holds against it:
//   1 the setting off, or another scheme: any change to the buttons at all
//   2 RT alone no longer passes, or passes twice
//   3 a pass right after the icon's one, or a player switch, because RT is still down
//   4 the button also does its own job (line change, protect puck, board play)
//   5 a button held since before RT counts as an icon, or is cut off
//   6 a tap becomes a saucer pass, a held button a tap
//   7 LB no longer cancels
//   8 the puck is lost while RT is down: an old request goes to a later pass
//   9 a button without a teammate swallows the pass
//  10 two teammates get one button, the passer gets one, a button moves while RT is down
//  11 with "manual passing" off the game passes when RT goes down, before an icon can be chosen
//  12 the trigger's pressure (the pass strength) is lost, or stays behind after RT and passes again

#include <array>
#include <cstdint>

struct PPCContext;

namespace nhl::icon_passing {

constexpr uint16_t kLB = 0x1, kRT = 0x8, kY = 0x10, kB = 0x20, kA = 0x40, kX = 0x80;
constexpr uint16_t kFaces = kY | kB | kA | kX;
constexpr uint16_t kPressure = 0xE000;  // how far RT is down, three bits: "manual passing" makes the strength of it
constexpr uint16_t kTrigger = kRT | kPressure;
constexpr uint8_t kFlag = 0x80;

constexpr int kSaucerTicks = 8;  // held this many input ticks (30 a second)
constexpr int kPulseTicks = 10;  // how long RT is shown to a game that passes on the press

struct Input {
  uint16_t buttons = 0;  // as sent
  bool on = false;       // the sender plays with icon passing
  bool skill_stick = false;
  bool puck = false;     // this pad's skater has it
  bool manual = false;   // the game passes when RT is let go, else when it goes down
  uint16_t mates = 0;    // the buttons that stand for a teammate
};

struct State {
  enum Phase : uint8_t { kIdle, kAiming, kPassing, kSpent } phase = kIdle;
  bool rt = false;        // was down
  uint16_t before = 0;    // face buttons down since before RT: the game keeps them
  uint16_t pressed = 0;   // the icon being pressed
  int ticks = 0;
  uint16_t request = 0;   // the icon the next pass goes to
  bool saucer = false;
};

// One input tick of one pad. Returns the buttons the game gets to see.
inline uint16_t Step(State& s, const Input& in) {
  const uint16_t clean = in.buttons;
  const bool rt = clean & kRT, fresh = rt && !s.rt;
  s.rt = rt;
  if (s.phase == State::kIdle) {
    s.request = 0;
    if (!fresh || !in.on || !in.skill_stick || !in.puck) return clean;
    s = {State::kAiming, true, uint16_t(clean & kFaces)};
  }
  const uint16_t faces = clean & kFaces;
  s.before &= faces;
  // Without the icons' buttons, and with RT only where the game is to act on it.
  const uint16_t rest = (clean & ~(kFaces | kTrigger)) | s.before;
  const uint16_t waiting = rest | (in.manual && rt ? clean & kTrigger : 0);
  const auto pass = [&](uint16_t icon, bool saucer) {
    s.phase = State::kPassing;
    s.request = icon;
    s.saucer = saucer;
    s.ticks = 0;
    return uint16_t(in.manual ? rest : rest | kRT);
  };

  if (s.phase == State::kAiming) {
    if (!in.puck || (clean & kLB)) {
      s.phase = clean & kTrigger ? State::kSpent : State::kIdle;
      return in.manual ? uint16_t(rest | (clean & kTrigger)) : rest;
    }
    if (s.pressed) {
      const bool down = faces & s.pressed;
      if (down && ++s.ticks < kSaucerTicks && rt) return waiting;
      return pass(s.pressed, down && s.ticks >= kSaucerTicks);
    }
    if (rt) {
      const uint16_t icons = faces & ~s.before & in.mates;
      s.pressed = icons & uint16_t(-icons);
      s.ticks = 0;
      return waiting;
    }
    return pass(0, false);
  }
  if (s.phase == State::kPassing) {
    // A press the game cannot act on yet (a skater in the middle of a move) stays up for a moment.
    if (in.puck && ++s.ticks < kPulseTicks) return uint16_t(in.manual ? rest : rest | kRT);
    s.phase = State::kSpent;
    s.request = 0;
  }
  if (!(clean & kTrigger)) s = {};
  return rest;
}

// The buttons of the skaters on the ice, by their place there (0 LD, 1 RD, 2 LW, 3 C, 4 RW, 5 the
// extra attacker): wings left and right, the centre on top, a defender below. The second defender
// takes the passer's own button, the extra attacker one that is left. 0: none.
inline std::array<uint16_t, 6> Icons(const std::array<bool, 6>& on_ice, int passer) {
  constexpr uint16_t kOwn[6] = {kA, 0, kX, kY, kB, 0};
  std::array<uint16_t, 6> icons{};
  uint16_t left = kFaces;
  const auto give = [&](int place, uint16_t button) {
    if (!on_ice[place] || place == passer || !(button & left)) return;
    icons[place] = button;
    left &= ~button;
  };
  for (int i = 0; i < 6; ++i) give(i, kOwn[i]);
  for (const int i : {1, 5})
    for (const uint16_t button : {kA, kX, kY, kB})
      if (!icons[i]) give(i, button);
  return icons;
}

// --- the game's side (icon_passing.cpp) ---

bool Allowed();  // the server has the mod on (the launcher sets NHL_ICON_PASSING_ALLOWED=0 when not)
bool Enabled();  // allowed, and the player's setting (icon_passing in the settings file; on unless switched off)
void SetEnabled(bool on);

// A pad of the merged record goes to its controller (sub_8360E5B0; `position` 0-11 in the lineup,
// `code` the lineup's controller). Rewrites the pad's buttons. Simulation thread.
void OnPad(uint8_t* base, uint32_t controller, uint32_t pad, uint32_t position, uint32_t code);

// Start of an A tick: the next pad is a new one. The game can put a record on twice before a tick.
void BeforeATick();

// The netcode's StartMatch, on every copy at the same record: nothing is left of the match before.
void StartMatch();

// The indicators were laid out (sub_83665BC0): finds the heads the icons stand over. Render thread.
void OnIndicators(PPCContext& ctx, uint8_t* base, uint32_t view);

struct Icon {
  uint16_t button = 0;
  float x = 0, y = 0;   // -1..1 over the screen
  float held = 0;       // 0..1 towards a saucer pass
  bool pressed = false;
};
// What to draw now; returns how many of `icons` are used.
int Shown(std::array<Icon, 8>& icons);

}  // namespace nhl::icon_passing
