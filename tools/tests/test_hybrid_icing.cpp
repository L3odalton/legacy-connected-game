// Controlled guest forecasts for races that are hard to stage with a controller.
// From the repo root in a VS developer prompt, see documentation/game/simulation-and-netplay.md.
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

#include "shared/gameplay/hybrid_icing.h"

namespace {
using nhl::icing::Decision;
using nhl::icing::Goalie;
constexpr uint32_t kRules = 0x83C85EE0, kAI = 0xA0000000, kMoves = 0xA0100000;
constexpr uint32_t kManager = 0xAAA10000;
int checks = 0;

struct Fixture {
  std::unordered_map<uint32_t, uint8_t> bytes;
  uint8_t Byte(uint32_t a) const {
    auto it = bytes.find(a);
    return it == bytes.end() ? 0 : it->second;
  }
  uint32_t Word(uint32_t a) const {
    return (uint32_t(Byte(a)) << 24) | (Byte(a + 1) << 16) | (Byte(a + 2) << 8) | Byte(a + 3);
  }
  void Put(uint32_t a, uint32_t v) {
    for (int i = 0; i < 4; ++i) bytes[a + i] = uint8_t(v >> (24 - i * 8));
  }
  void Float(uint32_t a, float v) { Put(a, std::bit_cast<uint32_t>(v)); }

  explicit Fixture(uint8_t attack = 0) {
    bytes[kRules + 60] = attack;
    bytes[kRules + 61] = 2;
    Float(0x83C97D40, 27.1526f);
    Float(0x83D095D8, 1);
    Put(0x83C1E89C, 0xAAA00000);
    Put(0xAAA001A8, kManager);
    Put(kManager + 28, kMoves);
    Put(kManager + 32, kAI);
    Put(kAI, 0x822BD008);
    Put(kMoves, 0x822A3940);
    for (int t = 0; t < 150; ++t) Puck(t, 0, 0, 28);
  }

  void Puck(int t, float x, float y, float z) {
    uint32_t a = kAI + 48 + 16 * t;
    Float(a, x);
    Float(a + 4, y);
    Float(a + 8, z);
  }

  uint32_t Racer(uint32_t slot, float x, float z, float vz, float speed = 0) {
    uint32_t player = 0xA0200000 + slot * 4096, entry = kAI + 0xF40 + slot * 64;
    Put(entry + 4, player);
    Put(entry + 48, 42);
    bytes[entry + 52] = 1;
    Put(player + 32, player + 256);
    bytes[player + 48] = uint8_t(slot / 7);
    Float(player + 304, x);
    Float(player + 312, z);
    uint32_t skate = kMoves + 16 + slot * 0x5E0;
    for (int t = 0; t < 60; ++t) {
      Float(skate + 16 * t, x);
      Float(skate + 16 * t + 8, z + vz * t);
      Float(skate + 960 + 4 * t, 1);
    }
    Float(skate + 1440, speed);
    return entry;
  }

  // The goalie of the team being iced, z towards his goal, speeds in metres per second.
  void Net(float end, float x, float z, float vx, float vz) {
    const uint32_t attack = Byte(kRules + 60), us = 0xA0300000, them = 0xA0301000, goalie = 0xA0302000;
    Put(0x83C1D26C + 4 * attack, us);
    Put(0x83C1D26C + 4 - 4 * attack, them);
    Float(us + 196, end);
    Put(them + 424 + 8, goalie);
    Put(goalie + 40, 1);
    Put(goalie + 32, goalie + 0xA00);
    Float(goalie + 0xA00 + 48, x);
    Float(goalie + 0xA00 + 56, z * end);
    Float(goalie + 0xA00 + 80, vx / 30);  // the game keeps it per tick
    Float(goalie + 0xA00 + 88, vz * end / 30);
    Float(0x83C97F88 + 40, 6);
    Float(0x83C97164 + 40, 10);
    Float(0x83C982B4 + 40, 0);
  }
  // A puck from (x, z) at a speed, z towards the goal.
  void Slide(float end, float x, float z, float vx, float vz) {
    for (int t = 0; t < 150; ++t) Puck(t, x + vx * t / 30, 0, (z + vz * t / 30) * end);
  }
  void Goes(const char* label, Goalie expected) const {
    auto actual = nhl::icing::GoalieGoes(*this);
    if (actual != expected) {
      std::fprintf(stderr, "FAIL goalie: %s (case %d, expected %d, got %d)\n", label, checks + 1, int(expected), int(actual));
      std::exit(1);
    }
    ++checks;
  }

  void Check(const char* label, Decision expected) const {
    auto actual = nhl::icing::Decide(*this);
    if (actual != expected) {
      std::fprintf(stderr, "FAIL %s (case %d, expected %d, got %d)\n", label, checks + 1,
                   int(expected), int(actual));
      std::exit(1);
    }
    ++checks;
  }
};
}  // namespace

int main() {
  using enum Decision;
  for (uint8_t team = 0; team < 2; ++team) {
    for (float end : {-1.f, 1.f}) {
      for (float x : {-6.f, 6.f}) {
        Fixture f(team);
        for (int t = 0; t < 150; ++t) f.Puck(t, x, 0, end * 28);
        uint32_t a = team * 7 + 1, d = (1 - team) * 7 + 1;
        f.Racer(d, x, end * 22, end * .2f);
        f.Racer(a, x, end * 21, end * .3f);
        f.Check("faster trailer 20 vs 25", Wave);
        f.Racer(a, x, end * 21, end * .25f);
        f.Check("one tick earlier", Wave);
        f.Racer(a, x, end * 22, end * .2f);
        f.Check("exact tie", Icing);
        f.Racer(a, x, end * 24, -end * .3f);
        f.Check("moving away", Icing);
        f.Racer(a + 5, x, end * 23, end * .25f);
        f.Check("sixth skater", Wave);
        auto goalie = f.Racer(d - 1, x, end * 27, 0);
        f.Put(f.Word(goalie + 4) + 40, 1);
        f.Check("goalie excluded", Wave);
        auto extra = f.Racer(d + 1, x, end * 26, end * .3f);
        f.Check("another defender wins", Icing);
        f.bytes[extra + 52] = 0;
        f.Check("inactive defender", Wave);
      }
    }
  }

  Fixture path;
  path.Racer(1, 5, 23, .2f);
  path.Racer(8, -5, 23, .2f);
  for (float wing : {-1.f, 1.f}) {
    for (int t = 0; t < 150; ++t) path.Puck(t, wing * std::min(5.f, t * .3f), 0, 28);
    path.Check("lateral motion", wing > 0 ? Wave : Icing);
  }
  for (int t = 0; t < 150; ++t) path.Puck(t, std::max(-5.f, 5.f - t * .5f), 0, 28);
  path.Check("changes corners", Icing);

  Fixture high;
  high.Racer(1, 0, 26, .3f);
  high.Racer(8, 0, 24, .25f);
  high.Check("playable", Wave);
  for (int t = 0; t < 12; ++t) high.Puck(t, 0, 1, 28);
  high.Check("overhead until defender arrives", Icing);

  Fixture dots;
  dots.Racer(1, 0, 20, .35f);
  dots.Racer(8, 0, 20, .25f);
  dots.Racer(2, 0, 22, .1f);
  dots.Check("slower teammate across dots", Pending);
  dots.Racer(2, 0, 22, .25f);
  dots.Check("co-leader across dots", Wave);
  dots.Racer(2, 0, 21.0566f, .35f);
  dots.Check("at dots", Wave);
  Fixture rim;
  rim.Racer(1, 0, 16, -.1f);
  rim.Racer(8, 0, 15, -.1f);
  for (int t = 0; t < 150; ++t) rim.Puck(t, 0, 0, 19 - .15f * t);
  rim.Check("returning rim", Wave);

  Fixture chase;
  auto a = chase.Racer(1, 0, 22, 0, .18f);
  chase.Check("missing defense", Stock);
  auto d = chase.Racer(8, 0, 23, 0, .06f);
  chase.Check("speed after tick 59", Wave);
  chase.Racer(1, 0, 22, 0);
  chase.Racer(8, 0, 23, 0);
  chase.Check("no intercept", Stock);
  chase.Put(a + 48, 150);
  chase.Put(d + 48, 151);
  chase.Check("beyond puck samples", Wave);
  chase.bytes[kMoves + 4] = 1;
  chase.Check("no selected pair", Stock);
  chase.Put(kAI + 8, a);
  chase.Put(kAI + 12, d);
  chase.Put(d + 48, 25);
  for (int lead = -1; lead <= 7; ++lead) {
    chase.Put(a + 48, 25 - lead);
    chase.Check("selected pair fallback", lead > 0 ? Wave : Icing);
  }
  chase.bytes[kAI + 4] = 1;
  chase.Check("disabled puck forecast", Stock);
  chase.bytes[kAI + 4] = 0;
  chase.bytes[kRules + 61] = 1;
  chase.Check("before confirmation", Stock);
  chase.bytes[kRules + 61] = 2;
  chase.bytes[kRules + 60] = 2;
  chase.Check("bad team", Stock);
  chase.bytes[kRules + 60] = 0;
  chase.Put(kManager + 32, 3);
  chase.Check("invalid forecast address", Stock);

  // The goalie's waiver: every way it could go wrong, for both teams, ends, wings and before and after the goal line.
  for (uint8_t team = 0; team < 2; ++team)
    for (float end : {-1.f, 1.f})
      for (float wing : {-1.f, 1.f})
        for (uint8_t phase : {1, 2}) {
          using enum Goalie;
          Fixture g(team);
          g.bytes[kRules + 61] = phase;
          g.Slide(end, wing * 8, 20, 0, 12);
          g.Net(end, 0, 26, 0, 0);
          g.Goes("in his crease", Stays);
          g.Net(end, wing * 2, 26, wing * 3, 0);
          g.Goes("moving inside his area", Stays);
          g.Net(end, wing * 4, 27, wing * 4, .5f);
          g.Goes("out to the wing for the puck", Plays);
          g.Net(end, -wing * 4, 27, -wing * 4, .5f);
          g.Goes("to the other wing", Stays);
          g.Net(end, wing * 4, 27, 0, 0);
          g.Goes("standing outside", Stays);
          g.Slide(end, wing * 6, 28.5f, -wing * 8, 0);
          g.Net(end, 0, 28.5f, wing * 3, 0);
          g.Goes("behind his net to stop a rim", Plays);
          g.bytes[0xA0302000 + 2337] = 1;
          g.Goes("deep inside his net's frame", Stays);
          g.bytes[0xA0302000 + 2337] = 0;
          g.Slide(end, wing * 8, 22, 0, 12);
          g.Net(end, wing * 6, 8, wing * 1, -7);
          g.Goes("to the bench", Stays);
          g.Slide(end, wing * 1.26f, -15, -wing * 1, 29);
          g.Net(end, 4, 18.15f, 2, -6);
          g.Goes("to the bench, his way crosses a far puck's", Stays);
          g.Slide(end, wing * 1, 12, 0, 3);
          g.Net(end, 0, 20, 0, -6);
          g.Goes("out of his net to a loose puck", Plays);
          g.Slide(end, 0, 22, 0, 6);
          g.Net(end, 0, 16, 0, 6);
          g.Goes("back to his net, the puck beyond it", Stays);
          g.Slide(end, 0, 19, 0, 1);
          g.Goes("a puck before his net", Plays);
          g.Slide(end, wing * 8, -20, 0, 12);
          g.Net(end, wing * 4, 27, wing * 4, .5f);
          g.Goes("a puck still far away", Stays);
          g.Put(0xA0302000 + 32, 0);
          g.Goes("pulled", Stays);
          g.bytes[kAI + 4] = 1;
          g.Goes("no forecast", Stock);
          g.bytes[kAI + 4] = 0;
          g.bytes[kRules + 61] = 0;
          g.Goes("no icing to wave off", Stock);
        }

  // Only the hybrid setting changes the rule.
  for (uint32_t setting = 0; setting < 4; ++setting)
    for (uint8_t force : {0, 1}) {
      Fixture s;
      s.Put(0x83C1D218, 0xAAB00000);
      s.Put(0xAAB00010, setting);
      s.bytes[0x83C95BF0 + 29] = force;
      const bool expected = setting == 3 || (force && setting);
      if (nhl::icing::Hybrid(s) != expected) return std::fprintf(stderr, "FAIL setting %u force %u\n", setting, force), 1;
      ++checks;
    }
  std::printf("PASS %d hybrid icing checks\n", checks);
}
