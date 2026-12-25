// View + Menu (Back + Start): the second way into the F1 menu, for a pad whose Xbox / PS button the
// system keeps (Steam, the Game Bar). Hold View, press Menu. The game never sees half of it:
//
// - The game acts on View the moment it goes down (the help popup of its menus, the manual), so a View
//   pressed alone is kept back. Menu while it is down: the pair, and neither reaches the game until both
//   are let go. Let go without Menu: the game gets a short tap of View then.
// - A View pressed while any other button is held is the game's at once: in play the game uses it only as
//   LB + Back (pull the goalie; its manual, page 8). So is one that another button joins.
// - Menu first is the game's pause, at once, and never the pair.
//
// Several guest threads read the pad, each with its own copy a few ms old: a sample older than the last
// one looked at changes nothing.

#pragma once

#include <cstdint>

namespace nhl {

class ViewMenuFilter {
 public:
  static constexpr uint16_t kStart = 0x0010, kBack = 0x0020;
  static constexpr int64_t kTapMs = 100;  // as long as a quick press; the game reads the pad every frame

  // The buttons the game gets for `buttons`, read at `ms`. *held: the pair is down.
  uint16_t Next(uint16_t buttons, int64_t ms, bool* held) {
    if (ms >= last_ms_) {
      last_ms_ = ms;
      Step(buttons, ms);
    }
    *held = state_ == State::kPair && (buttons & (kStart | kBack)) == (kStart | kBack);
    switch (state_) {
      case State::kWaiting: return buttons & ~kBack;
      case State::kPair: return buttons & ~(kStart | kBack);
      case State::kTap: return buttons | kBack;
      default: return buttons;
    }
  }

  // Goes up with every change of what the game gets that the pad itself did not make.
  uint32_t changes() const { return changes_; }

 private:
  enum class State { kIdle, kWaiting, kPair, kGames, kTap };

  void Step(uint16_t buttons, int64_t ms) {
    const bool view = (buttons & kBack) != 0, menu = (buttons & kStart) != 0;
    const bool others = (buttons & ~(kStart | kBack)) != 0;
    if (state_ == State::kTap && ms >= tap_until_) Go(State::kIdle);
    switch (state_) {
      case State::kIdle:
        if (view) Go(menu || others ? State::kGames : State::kWaiting);
        break;
      case State::kWaiting:
        if (!view) {
          tap_until_ = ms + kTapMs;
          Go(State::kTap);
        } else if (others) {
          Go(State::kGames);
        } else if (menu) {
          Go(State::kPair);
        }
        break;
      case State::kPair:
        if (!view && !menu) Go(State::kIdle);
        break;
      case State::kGames:
        if (!view) Go(State::kIdle);
        break;
      case State::kTap: break;
    }
  }
  void Go(State state) {
    state_ = state;
    ++changes_;
  }

  State state_ = State::kIdle;
  int64_t last_ms_ = INT64_MIN, tap_until_ = 0;
  uint32_t changes_ = 0;
};

}  // namespace nhl
