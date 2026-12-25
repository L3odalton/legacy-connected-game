// Which pad's button icons to show (shared/input/pad_choice.h) and what counts as using one
// (the SDK's rex/input/pad_use.h). test_pad_choice.ps1
#include "shared/input/pad_choice.h"

#include <cstdio>

using namespace rex::input;
using nhl::PadChoice;

static int g_failed = 0;
#define CHECK(x) ((x) ? void() : (std::printf("FAILED %d: %s\n", __LINE__, #x), void(++g_failed)))

static PadUse Pad(uint32_t device, PadKind kind, uint64_t connected, uint64_t used = 0, uint32_t control = 1) {
  PadUse p;
  p.connected = true, p.device = device, p.kind = kind, p.connected_at = connected, p.used_at = used, p.last_control = control;
  return p;
}

int main() {
  constexpr auto X = PadKind::kXbox, S = PadKind::kPlayStation, U = PadKind::kUnknown;
  {  // plugging in and out
    PadChoice c;
    CHECK(!c.Next({}, false, 1000));
    CHECK(!c.Next({Pad(1, U, 1000)}, false, 2000));
    CHECK(c.Next({Pad(1, U, 1000), Pad(2, S, 5000)}, false, 5000));   // plugged in last
    CHECK(c.Next({Pad(1, U, 1000), Pad(2, S, 5000)}, false, 9000));
    CHECK(!c.Next({Pad(1, U, 1000)}, false, 9100));                   // out again
    CHECK(c.Next({Pad(3, S, 9200)}, false, 9200));
    CHECK(c.Next({}, false, 9300));                                   // none left: stays
  }
  {  // both there at the start: the first slot, until one is used
    PadChoice c;
    CHECK(!c.Next({Pad(1, X, 1000), Pad(2, S, 1010)}, false, 2000));
    CHECK(c.Next({Pad(1, X, 1000), Pad(2, S, 1010, 3000)}, false, 3000));
  }
  {  // two players: the shown one keeps the icons while it is played
    PadChoice c;
    int changes = 0;
    bool was = c.Next({Pad(1, X, 1, 10000), Pad(2, S, 1)}, false, 10000);
    uint64_t x = 10000, s = 0;
    for (uint64_t t = 10000; t < 60000; t += 25) {
      if (t % 700 == 0) x = t;
      if (t % 450 == 0) s = t;
      const bool now = c.Next({Pad(1, X, 1, x, 1), Pad(2, S, 1, s, 2)}, false, t);
      changes += now != was, was = now;
    }
    CHECK(changes == 0 && !was);
    CHECK(!c.Next({Pad(1, X, 1, x), Pad(2, S, 1, 60500)}, false, x + PadChoice::kQuietMs - 1));
    CHECK(c.Next({Pad(1, X, 1, x), Pad(2, S, 1, 60500)}, false, x + PadChoice::kQuietMs));
    CHECK(c.Next({Pad(1, X, 1, x), Pad(2, S, 1, 60500)}, false, 900000));  // nobody plays: stays
    CHECK(!c.Next({Pad(1, X, 1, 910000), Pad(2, S, 1, 60500)}, false, 910000));
  }
  {  // the game ignores the other pads
    PadChoice c;
    CHECK(!c.Next({Pad(1, X, 1), Pad(2, S, 1, 5000)}, true, 9000));
  }
  {  // one pad there twice (DS4Windows): PlayStation after three common presses, and it stays so
    PadChoice c;
    bool now = false;
    for (int i = 0; i < 8; ++i) {
      const uint64_t t = 10000 + i * 400;
      const uint32_t button = 1u << (i % 4);
      c.Next({Pad(1, S, 1, i ? t - 400 : 0, i ? 1u << ((i - 1) % 4) : 0), Pad(2, X, 1, t, button)}, false, t);
      now = c.Next({Pad(1, S, 1, t + 12, button), Pad(2, X, 1, t, button)}, false, t + 12);
      now = c.Next({Pad(1, S, 1, t + 12, button), Pad(2, X, 1, t, button)}, false, t + 300);
      if (i >= 3) CHECK(now);
    }
    CHECK(c.twin());
    CHECK(!c.Next({Pad(2, X, 1, 20000)}, false, 20000));  // the tool hides the real one
  }
  {  // drift, noise and holding are no use; a press, a stick or a trigger is
    PadUseTracker t;
    t.Connect(S, 1, 2);
    X_INPUT_GAMEPAD g{};
    for (int i = 0; i < 200; ++i) {
      g.thumb_lx = int16_t(6000 + (i % 7) * 500), g.thumb_ry = int16_t(-4000 + (i % 3) * 200), g.left_trigger = uint8_t(i % 30);
      t.Update(g);
    }
    CHECK(t.use.used_at == 0);
    g = {};
    g.buttons = X_INPUT_GAMEPAD_A;
    t.Update(g);
    CHECK(t.use.used_at != 0 && t.use.last_control == X_INPUT_GAMEPAD_A);
    t.use.used_at = 0;
    for (int i = 0; i < 50; ++i) t.Update(g);  // held
    CHECK(t.use.used_at == 0);
    g.thumb_rx = 30000;
    t.Update(g);
    CHECK(t.use.last_control == kUseRightStick);
    t.use.used_at = 0;
    g.thumb_rx = 15000, t.Update(g);  // jitter round the threshold
    g.thumb_rx = 17000, t.Update(g);
    CHECK(t.use.used_at == 0);
    g.right_trigger = 200, t.Update(g);
    CHECK(t.use.last_control == kUseRightTrigger);
  }
  std::printf(g_failed ? "pad choice: %d FAILED\n" : "pad choice: ok\n", g_failed);
  return g_failed != 0;
}
