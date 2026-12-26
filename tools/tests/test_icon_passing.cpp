// The button logic of icon passing (shared/gameplay/icon_passing.h; its list of failures is numbered there).
// From the repo root: clang++ -std=c++20 -I. tools/tests/test_icon_passing.cpp -o <exe>
#include <cstdio>
#include <vector>

#include "shared/gameplay/icon_passing.h"

using namespace nhl::icon_passing;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) ++failures, std::printf("FAIL %s\n", what);
}

struct Pad {
  Input in{.skill_stick = true, .puck = true, .mates = kFaces};
  State s;
  bool flag = true;
  bool launched = false;  // the game passed
  uint16_t seen = 0, to = 0;
  bool saucer = false;
  int passes = 0;

  // The game's side of a pass: on the press, or in manual passing when RT is let go.
  uint16_t Tick(uint16_t buttons) {
    in.buttons = buttons;
    in.on = flag;
    const uint16_t was = seen;
    seen = Step(s, in);
    const bool go = in.manual ? (was & kRT) && !(seen & kRT) && !(seen & kLB) : bool(seen & kRT);
    if (go && in.puck) {
      ++passes, to = s.request, saucer = s.saucer;
      in.puck = false;
    }
    return seen;
  }
  void Hold(uint16_t buttons, int ticks) { while (ticks--) Tick(buttons); }
};
}  // namespace

int main() {
  // 1: untouched without the flag, and in another scheme
  for (int off = 0; off < 2; ++off) {
    Pad p;
    p.flag = off;
    p.in.skill_stick = !off;
    p.in.manual = true;
    bool same = true;
    for (const uint16_t b : {0, 8, 0x48, 0x88, 8, 0x18, 0, 0x40, 1, 9})
      same &= p.Tick(b) == b;
    Check(same, "1 off or another scheme: the buttons stay as they are");
  }
  for (const bool manual : {false, true}) {
    const auto fresh = [&] { Pad p; p.in.manual = manual; return p; };
    {  // 2, 11
      Pad p = fresh();
      p.Hold(kRT, 6);
      Check(p.passes == 0, "11 no pass while RT is down");
      p.Hold(0, 4);
      Check(p.passes == 1 && p.to == 0, "2 RT alone: one ordinary pass");
    }
    for (const uint16_t icon : {kA, kB, kX, kY}) {  // 3, 4, 6
      Pad p = fresh();
      uint16_t shown = 0;
      p.Hold(kRT, 3);
      for (int i = 0; i < 3; ++i) shown |= p.Tick(kRT | icon);
      for (int i = 0; i < 20; ++i) shown |= p.Tick(kRT) & (p.passes ? kFaces | kRT : kFaces) & (i ? 0xFFFF : kFaces);
      Check(p.passes == 1 && p.to == icon && !p.saucer, "6 a tap passes to that icon");
      Check(!(shown & kFaces), "4 the button does nothing else");
      p.in.puck = true;
      p.Hold(kRT, 5);
      Check(p.passes == 1 && !(p.seen & kRT), "3 RT still down: nothing more");
      p.Hold(0, 2);
      p.Hold(kRT, 2);
      p.Hold(0, 3);
      Check(p.passes == 2 && p.to == 0, "8 the next pass is an ordinary one");
    }
    {  // 6
      Pad p = fresh();
      p.Hold(kRT, 2);
      p.Hold(kRT | kX, kSaucerTicks + 4);
      Check(p.passes == 1 && p.to == kX && p.saucer, "6 held: a saucer pass");
    }
    {  // RT and the button let go together
      Pad p = fresh();
      p.Hold(kRT, 2);
      p.Hold(kRT | kY, 2);
      p.Hold(0, 4);
      Check(p.passes == 1 && p.to == kY && !p.saucer, "6 both let go at once: still that icon");
    }
    {  // 5
      Pad p = fresh();
      p.Hold(kA, 3);
      p.Hold(kA | kRT, 3);
      Check(p.seen & kA, "5 a button from before stays with the game");
      p.Hold(kRT, 2);
      p.Hold(kRT | kA, 2);
      p.Hold(kRT, 2);
      Check(p.passes == 1 && p.to == kA, "5 pressed again it is the icon");
    }
    {  // 7
      Pad p = fresh();
      p.Hold(kRT, 3);
      p.Tick(kRT | kLB);
      Check(p.seen & kLB, "7 the game sees LB");
      p.Hold(kRT | kA, 3);
      p.Hold(0, 3);
      Check(p.passes == 0 || p.to == 0, "7 LB cancels the icons");
      if (!manual) Check(p.passes == 0, "7 and the pass");
    }
    {  // 8
      Pad p = fresh();
      p.Hold(kRT, 2);
      p.Hold(kRT | kB, 1);
      p.in.puck = false;
      p.Hold(kRT, 5);
      p.Hold(0, 2);
      Check(p.passes == 0 && p.s.request == 0, "8 the puck lost: no request is left");
    }
    {  // 9
      Pad p = fresh();
      p.in.mates = kA | kX;
      p.Hold(kRT, 2);
      p.Hold(kRT | kB, 3);
      p.Hold(kRT | kX, 2);
      p.Hold(kRT, 1);
      Check(p.passes == 1 && p.to == kX, "9 a button without a teammate is passed over");
    }
    {  // 12: the trigger comes down in steps and goes up in steps
      Pad p = fresh();
      p.Hold(0x4000 | kRT, 1);
      p.Hold(kTrigger, 3);
      Check((p.seen & kPressure) == (manual ? kPressure : 0), "12 the game sees how far RT is down");
      p.Hold(kTrigger | kY, 2);
      p.Hold(kTrigger, 1);
      Check(p.passes == 1 && p.to == kY && !(p.seen & kPressure), "12 no pressure is left when the icon passes");
      p.in.puck = true;
      bool quiet = true;
      for (const uint16_t b : {0xE008, 0xE008, 0xE008, 0xE008, 0xE008, 0xE008, 0xE008, 0xE008, 0xE008, 0xE008, 0xE008, 0x6000, 0x2000, 0})
        p.Tick(b), quiet &= manual ? !(p.seen & kTrigger) : !(p.seen & kPressure);
      Check(quiet, "12 letting go of RT afterwards is hidden");
      Check(p.s.phase == State::kIdle, "12 and the next pull counts again");
    }
    {  // without the puck RT belongs to the game
      Pad p = fresh();
      p.in.puck = false;
      Check(p.Tick(kRT | kA) == (kRT | kA), "without the puck nothing changes");
      p.in.puck = true;
      Check(p.Tick(kRT) == kRT, "RT down since before the puck: a one-touch pass as ever");
    }
  }
  // 10: every line-up, every passer
  for (int mask = 0; mask < 64; ++mask)
    for (int passer = 0; passer < 6; ++passer) {
      if (!(mask >> passer & 1)) continue;
      std::array<bool, 6> on{};
      int mates = -1;
      for (int i = 0; i < 6; ++i) mates += on[i] = mask >> i & 1;
      const auto icons = Icons(on, passer);
      uint16_t used = 0;
      int given = 0;
      bool ok = icons[passer] == 0;
      for (int i = 0; i < 6; ++i) {
        if (!icons[i]) continue;
        ok &= on[i] && !(used & icons[i]) && !(icons[i] & (icons[i] - 1));
        used |= icons[i];
        ++given;
      }
      Check(ok && given == (mates < 4 ? mates : 4), "10 one button for each teammate");
    }
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures != 0;
}
