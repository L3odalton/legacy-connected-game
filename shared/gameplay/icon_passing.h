#pragma once
// Icon passing: hold RT with the puck, and each teammate shows a button; pressing it passes to him.
// Held until the ring is full it is a saucer pass, which leaves when the button is let go. Skill Stick only (the other schemes pass with these buttons),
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
//  13 the saucer pass leaves when the ring is full, with the button still down
//  14 icons, or a pass, while the game is paused; one that was aimed before leaves when it goes on
//     Online the simulation runs on for some ticks after START, the other player can pause, and the
//     pause can begin and end a tick before or after the pads show it, or without a pad in it
//  15 other buttons than in NHL 27; with six skaters, or the goalie passing, one of five has none
//  16 RB as an icon also begins the game's saucer pass; a button let go after RT does its own job then
//  17 LB as the cancel also does its own job: the game makes a deke of it, then or while it stays down
//  18 a cancel goes to a later pass, or the strength is still there after it and a pass leaves
//  19 a skater goes off while RT is down: his icon stays with him, the one who comes on gets none, or
//     another skater's button changes; the same for one who comes out of the penalty box
//  20 the goalie passes with four skaters out: RB although one of the four others is free
// And what only the game shows (tools/e2e/icon_passing_test.ps1):
//  21 an icon's pass is as hard as RT was down, not as hard as the way to the receiver asks for
//  22 a tapped icon's pass is lifted by the game's own choice (its contextual saucer passes)

#include <array>
#include <cstdint>

struct PPCContext;

namespace nhl::icon_passing {

constexpr uint16_t kLB = 0x1, kRB = 0x2, kRT = 0x8, kY = 0x10, kB = 0x20, kA = 0x40, kX = 0x80;
constexpr uint16_t kIcons = kY | kB | kA | kX | kRB;
constexpr uint16_t kStart = 0x800;
constexpr uint16_t kPressure = 0xE000;  // how far RT is down, three bits: "manual passing" makes the strength of it
constexpr uint16_t kTrigger = kRT | kPressure;
constexpr uint8_t kFlag = 0x80;

constexpr int kSaucerTicks = 8;  // held this many input ticks (30 a second)
constexpr int kPulseTicks = 10;  // how long RT is shown to a game that passes on the press

struct Input {
  uint16_t buttons = 0;  // as sent
  bool on = false;       // the sender plays with icon passing
  bool skill_stick = false;
  bool puck = false;     // this pad's player has it
  bool paused = false;
  bool cut = false;      // there was a pause since the last step
  bool manual = false;   // the game passes when RT is let go, else when it goes down
  uint16_t mates = 0;    // the buttons that stand for a teammate
};

struct State {
  enum Phase : uint8_t { kIdle, kAiming, kPassing, kSpent } phase = kIdle;
  bool rt = false;        // was down
  uint16_t before = 0;    // our buttons down since before RT: the game keeps them
  uint16_t hidden = 0;    // our buttons still down after their use: the game never sees them
  uint16_t pressed = 0;   // the icon being pressed
  int ticks = 0;
  uint16_t request = 0;   // the icon the next pass goes to
  bool saucer = false;
  bool cancel = false;    // the game is to forget the strength (icon_passing.cpp does it, and clears this)
  uint16_t seen = 0;      // what the game saw last
};

inline uint16_t Advance(State& s, const Input& in) {
  const uint16_t clean = in.buttons;
  const bool rt = clean & kRT, fresh = rt && !s.rt;
  s.rt = rt;
  s.hidden &= clean;
  if (s.phase == State::kIdle) {
    s.request = 0;
    const uint16_t seen = clean & ~s.hidden;
    if (fresh) s.cancel = false;
    if (!fresh || !in.on || !in.skill_stick || !in.puck || in.paused) return seen;
    s = {.phase = State::kAiming, .rt = true, .before = uint16_t(seen & (kIcons | kLB | kStart)), .hidden = s.hidden, .seen = s.seen};
  }
  const uint16_t ours = clean & kIcons;
  s.before &= clean;
  // Without our buttons, and with RT only where the game is to act on it.
  const uint16_t rest = (clean & ~(kIcons | kTrigger | s.hidden)) | s.before;
  const uint16_t waiting = rest | (in.manual && rt ? clean & kTrigger : 0);
  // Out of the icons. A button of ours that is still down stays hidden until it is let go.
  const auto leave = [&] {
    const uint16_t hidden = ours & ~s.before;
    if (clean & kTrigger)
      s.phase = State::kSpent, s.pressed = s.request = 0;
    else
      s = {.hidden = uint16_t(hidden | (s.hidden & kLB)), .cancel = s.cancel};
  };
  const auto pass = [&](uint16_t icon, bool saucer) {
    s.phase = State::kPassing;
    s.request = icon;
    s.saucer = saucer;
    s.ticks = 0;
    return uint16_t(in.manual ? rest : rest | kRT);
  };

  if (s.phase == State::kAiming) {
    if (in.cut || (clean & ~s.before & kStart)) {
      const uint16_t trigger = s.seen & kTrigger;  // RT can be up by now: not a release to the game
      leave();
      s.cancel = in.manual;
      return in.manual ? uint16_t(rest | trigger) : rest;
    }
    const uint16_t off = in.puck ? clean & ~s.before & kLB : 0;
    if (!in.puck || off) {  // LB calls it off, and the game never sees it: it would make a deke of it
      s.hidden |= off;
      leave();
      s.cancel = in.manual && off;
      return (in.manual ? uint16_t(rest | (clean & kTrigger)) : rest) & ~off;
    }
    if (s.pressed) {
      const bool down = ours & s.pressed;
      if (down && s.ticks < kSaucerTicks) ++s.ticks;
      if (down && rt) return waiting;
      return pass(s.pressed, s.ticks >= kSaucerTicks);
    }
    if (rt) {
      const uint16_t icons = ours & ~s.before & ~s.hidden & in.mates;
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
  if (!(clean & kTrigger)) leave();
  return rest;
}

// One input tick of one pad. Returns the buttons the game gets to see: in a pause what it saw before.
inline uint16_t Step(State& s, const Input& in) {
  if (in.paused && s.phase != State::kIdle) return s.seen;
  const uint16_t seen = Advance(s, in);
  s.seen = seen;
  return seen;
}

// The skaters by their place on the ice (0 LD, 1 RD, 2 LW, 3 C, 4 RW, 5 the extra attacker; 0: nobody) and
// their buttons, dealt as in NHL 27: all but RD have their own, and RD takes the passer's. When the goalie
// passes RD has the first that is free: RB with five skaters, with four the missing one's.
struct Deal {
  std::array<uint32_t, 6> player{};
  std::array<uint16_t, 6> icon{};  // an empty place keeps its button for the one who comes on
};

// Who is on the ice now. `passer` is his place, -1 the goalie. A button stays with its skater, else with
// his place, so nobody's changes while RT is down.
inline void Renew(Deal& d, const std::array<uint32_t, 6>& now, int passer) {
  constexpr uint16_t kOwn[6] = {kA, 0, kX, kY, kB, kRB};
  const Deal old = d;
  d = {now, {}};
  uint16_t used = 0;
  const auto give = [&](int i, uint16_t button) {
    if (i != passer && !d.icon[i] && button && !(used & button)) d.icon[i] = button, used |= button;
  };
  for (int i = 0; i < 6; ++i)
    for (int k = 0; k < 6; ++k)
      if (now[i] && old.player[k] == now[i]) give(i, old.icon[k]);
  for (int i = 0; i < 6; ++i) give(i, old.icon[i]);
  for (int i = 0; i < 6; ++i)
    if (now[i]) give(i, kOwn[i]);
  if (now[1] && passer >= 0) give(1, kOwn[passer]);
  for (int i = 0; i < 6; ++i)
    for (const uint16_t button : {kA, kX, kY, kB, kRB})
      if (now[i]) give(i, button);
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

// The game goes into a pause (sub_82E268C0, the start of an A tick, the same one on every copy).
void PauseBegins();

// The guest player this pad's icon stands for now, 0 none. For the test driver.
uint32_t Receiver(uint32_t position, uint16_t button);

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
