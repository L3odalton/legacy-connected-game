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
  Input in{.skill_stick = true, .puck = true, .mates = kIcons};
  State s;
  bool flag = true;
  bool launched = false;  // the game passed
  uint16_t seen = 0, acted = 0, to = 0;
  bool saucer = false;
  int passes = 0;

  bool live = true;    // the simulation runs: the game acts on what it sees
  bool armed = false;  // the game has a strength to pass with
  // The game's side of a pass: on the press, or in manual passing when RT is let go. A fresh LB drops the strength.
  uint16_t Tick(uint16_t buttons) {
    in.buttons = buttons;
    in.on = flag;
    const uint16_t was = acted;
    seen = Step(s, in);
    if (!live) return seen;
    acted = seen;
    if (seen & ~was & kRT) armed = true;
    if (seen & ~was & kLB) armed = false;
    const bool go = in.manual ? armed && (was & kRT) && !(seen & kRT) : bool(seen & kRT);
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
    for (const uint16_t b : {0, 8, 0x48, 0x88, 8, 0x18, 0, 0x40, 1, 9, 0xA, 2, 0})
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
    for (const uint16_t icon : {kA, kB, kX, kY, kRB}) {  // 3, 4, 6
      Pad p = fresh();
      uint16_t shown = 0;
      p.Hold(kRT, 3);
      for (int i = 0; i < 3; ++i) shown |= p.Tick(kRT | icon);
      for (int i = 0; i < 20; ++i) shown |= p.Tick(kRT) & (p.passes ? kIcons | kRT : kIcons) & (i ? 0xFFFF : kIcons);
      Check(p.passes == 1 && p.to == icon && !p.saucer, "6 a tap passes to that icon");
      Check(!(shown & kIcons), "4, 16 the button does nothing else");
      p.in.puck = true;
      p.Hold(kRT, 5);
      Check(p.passes == 1 && !(p.seen & kRT), "3 RT still down: nothing more");
      p.Hold(0, 2);
      p.Hold(kRT, 2);
      p.Hold(0, 3);
      Check(p.passes == 2 && p.to == 0, "8 the next pass is an ordinary one");
    }
    for (const bool rt_first : {false, true}) {  // 6, 13
      Pad p = fresh();
      p.Hold(kRT, 2);
      p.Hold(kRT | kX, 60);
      Check(p.passes == 0 && p.s.ticks == kSaucerTicks, "13 held: the ring is full and he waits");
      p.Hold(rt_first ? kX : kRT, 2);
      Check(p.passes == 1 && p.to == kX && p.saucer, "6 let go: a saucer pass");
      bool quiet = true;
      for (int i = 0; i < 5; ++i) quiet &= !(p.Tick(rt_first ? kX : 0) & kX);
      Check(quiet, "16 the button still down after RT does nothing");
      p.Tick(0);
      Check(p.Tick(kX) == kX, "16 pressed again it is the game's");
    }
    {  // 6: just short of the full ring
      Pad p = fresh();
      p.Hold(kRT, 2);
      p.Hold(kRT | kX, kSaucerTicks);
      p.Hold(kRT, 1);
      Check(p.passes == 1 && !p.saucer, "6 short of the full ring: along the ice");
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
    for (const bool aimed : {false, true}) {  // 7
      Pad p = fresh();
      p.Hold(kRT, 3);
      if (aimed) p.Hold(kRT | kY, 2);
      const uint16_t on = kRT | (aimed ? kY : 0);
      p.Tick(on | kLB);
      Check(p.seen & kLB, "7 the game sees LB, its own cancel");
      bool quiet = true;
      for (const uint16_t b : {uint16_t(on | kLB), uint16_t(kRT | kA), uint16_t(kRT | kRB), kRB, kRB})
        quiet &= !(p.Tick(b) & (kIcons | kTrigger));
      Check(quiet, "7 what is still down does nothing, once RT is up either");
      p.Hold(0, 3);
      Check(p.passes == 0, "7 no pass");
      p.Hold(kRT, 2);
      p.Hold(kRT | kA, 2);
      p.Hold(kRT, 2);
      Check(p.passes == 1 && p.to == kA, "7 the next one is an icon again");
    }
    {  // 5, 7: LB or RB from before RT is the game's
      Pad p = fresh();
      p.Hold(kLB | kRB, 3);
      p.Hold(kLB | kRB | kRT, 2);
      Check((p.seen & (kLB | kRB)) == (kLB | kRB) && p.s.phase == State::kAiming, "7 LB from before RT calls nothing off");
      p.Hold(kRT, 1);
      p.Tick(kRT | kLB);
      Check(p.s.phase == State::kSpent, "7 pressed again it does");
    }
    // 14: `late`/`early` ticks between the pause and what the pads know of it; `blind` no pad comes in it;
    // `start` the ticks START is down before it (0: the other player's pause); `kept` RT stays down through it.
    for (const bool aimed : {false, true}) for (const int start : {0, 1, 4}) for (const bool blind : {false, true})
      for (const bool kept : {false, true}) for (const int late : {0, 1}) {
        Pad p = fresh();
        const uint16_t held = kRT | (aimed ? kA : 0);
        p.Hold(kRT, 3);
        if (aimed) p.Hold(held, 3);
        p.Hold(held | kStart, start);
        Check(!start || p.s.phase != State::kAiming, "14 START calls the icons off");
        p.in.cut = true;
        p.live = false;
        if (!blind) {
          p.in.paused = true;
          p.Hold(held, 5);
          if (!kept) p.Hold(0, 5);
          Check(p.passes == 0, "14 nothing passes in the pause");
        }
        const uint16_t after = kept ? held : 0;
        p.live = true;
        if (!blind) p.Hold(after, late);  // the simulation runs, the pads do not know it yet
        p.in.paused = false;
        p.Tick(after);
        p.in.cut = false;
        p.Hold(after, 5);
        p.Hold(0, 10);
        Check(p.passes == 0 && p.seen == 0, "14 nothing leaves when it goes on");
        p.Hold(kRT, 2);
        p.Hold(kRT | kA, 2);
        p.Hold(kRT, 2);
        Check(p.passes == 1 && p.to == kA, "14 the next one is an icon again");
      }
    {  // 14: RT goes down in the pause
      Pad p = fresh();
      p.in.paused = true;
      p.Hold(kRT, 5);
      Check(p.s.phase == State::kIdle, "14 no icons in the pause");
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
  // 10, 15: every line-up, every passer, -1 the goalie
  for (int mask = 0; mask < 64; ++mask)
    for (int passer = -1; passer < 6; ++passer) {
      if (passer < 0 ? mask >> 5 & 1 : !(mask >> passer & 1)) continue;
      std::array<bool, 6> on{};
      int mates = passer < 0 ? 0 : -1;
      for (int i = 0; i < 6; ++i) mates += on[i] = mask >> i & 1;
      const auto icons = Icons(on, passer);
      uint16_t used = 0;
      int given = 0;
      bool ok = passer < 0 || icons[passer] == 0;
      constexpr uint16_t kFixed[6] = {kA, 0, kX, kY, kB, kRB};
      for (int i = 0; i < 6; ++i) ok &= !icons[i] || i == 1 || icons[i] == kFixed[i];
      for (int i = 0; i < 6; ++i) {
        if (!icons[i]) continue;
        ok &= on[i] && !(used & icons[i]) && !(icons[i] & (icons[i] - 1));
        used |= icons[i];
        ++given;
      }
      Check(ok && given == mates, "10, 15 one button for each teammate, from the same table");
    }
  // 15: as filmed in NHL 27 (26.12.2026). Rows: who has the puck; LD RD LW C RW extra.
  constexpr std::array<uint16_t, 6> kFilmed[6] = {{0, kA, kX, kY, kB, kRB}, {kA, 0, kX, kY, kB, kRB}, {kA, kX, 0, kY, kB, kRB},
                                                  {kA, kY, kX, 0, kB, kRB}, {kA, kB, kX, kY, 0, kRB}, {kA, kRB, kX, kY, kB, 0}};
  for (int passer = 0; passer < 6; ++passer) Check(Icons({1, 1, 1, 1, 1, 1}, passer) == kFilmed[passer], "15 as in NHL 27");
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures != 0;
}
