// The collision engine's rigid bodies never hold a value that is not a number. In an online match (2026-12-27) a check
// on the goalie broke a body 0.4 s later: the contact stack filled up (contact_stack_guard.cpp), players spun and lost
// their heads, the copies drifted apart and the match went back to the period's start, five times, on both PCs alike. A puck
// broken on purpose fills the stack with the same 297 records.
//
// An object has three states of 0x100 bytes from +144 (physics_body.h; +8 the one that is now, +12 next, +16 to
// spare). Nothing the game writes into one is checked, and one bad value makes the rest bad at the next step:
// sub_834CBEE8, which works out speed and axes after every change, divides by the turn's length, and its speed limit
// lets not-a-number pass. So
//  - a bad impulse, pose, push or speed given to an object is left out: the object goes on as it was;
//  - a state that is broken all the same is set to rest in its last whole pose, in sub_834CBEE8.
// Both follow from the simulation's own values, so every copy does the same. Each is logged, with the contact it
// came from: which place makes the first bad value is not known yet.
//
// NHL_TEST_BODY=<impulse|push|position|momentum|turn>[:<kind>] (rigs, every copy): now and then that value is not a
// number, with a kind each time for the objects of that kind; =stats: the largest impulse and spin so far.
// NHL_BODY_GUARD=0: as the game has it.

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/runtime/physics_body.h"

namespace {
using namespace nhl::physics;

constexpr uint32_t kStates = 144, kStateSize = 256, kKind = 124;
constexpr uint32_t kNow = 8, kNext = 12, kSpare = 16;

enum class Test { kNone, kImpulse, kPush, kPosition, kMomentum, kTurn, kStats };
Test Testing() {
  static const Test test = [] {
    const char* v = std::getenv("NHL_TEST_BODY");
    const std::string_view all = v ? v : "", s = all.substr(0, all.find(':'));
    return s == "impulse" ? Test::kImpulse : s == "push" ? Test::kPush : s == "position" ? Test::kPosition : s == "momentum" ? Test::kMomentum
         : s == "turn" ? Test::kTurn : s == "stats" ? Test::kStats : Test::kNone;
  }();
  return test;
}
bool On() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_BODY_GUARD");
    return !(v && *v == '0');
  }();
  return on;
}

float Float(uint8_t* base, uint32_t at) { return std::bit_cast<float>(uint32_t(REX_LOAD_U32(at))); }
void Vector(uint8_t* base, uint32_t at, float* v) { for (int i = 0; i < 4; ++i) v[i] = Float(base, at + i * 4); }
void Store(uint8_t* base, uint32_t at, const float* v) {
  for (int i = 0; i < 4; ++i) REX_STORE_U32(at + i * 4, std::bit_cast<uint32_t>(v[i]));
}
uint32_t StateAt(uint32_t object, uint32_t index) { return object + kStates + index * kStateSize; }
void Load(uint8_t* base, uint32_t at, State& s) {
  Vector(base, at, s.position), Vector(base, at + 16, s.momentum), Vector(base, at + 32, s.spin), Vector(base, at + 48, s.turn);
}

// Some steps of the match, the same ones on every copy: picked by where a body is.
bool Unlucky(uint8_t* base, uint32_t object, uint32_t one_in) {
  static const uint32_t kind = [] {
    const char* v = std::getenv("NHL_TEST_BODY");
    const char* k = v ? std::strchr(v, ':') : nullptr;
    return k ? uint32_t(std::atoi(k + 1)) : ~0u;
  }();
  if (kind != ~0u) return REX_LOAD_U32(object + kKind) == kind;
  const uint32_t at = StateAt(object, REX_LOAD_U32(object + kNow));
  const uint32_t h = (REX_LOAD_U32(at) * 0x9E3779B1u) ^ (REX_LOAD_U32(at + 8) * 0x85EBCA77u);
  return (h >> 8) % one_in == 1;  // not 0: the puck on its dot
}

// The contact being resolved, for the log.
struct Contact { uint32_t at = 0; float bounce = 0, friction = 0, limit = 0; };
thread_local Contact t_contact;

bool Loud() {
  static std::atomic<uint32_t> times{0};
  const uint32_t n = times.fetch_add(1, std::memory_order_relaxed);
  return n < 40 || n % 10000 == 0;
}
void LogContact(uint8_t* base) {
  const uint32_t c = t_contact.at;
  if (!c) return;
  float point[4], normal[4], along[4];
  Vector(base, c + 32, point), Vector(base, c + 48, normal), Vector(base, c + 64, along);
  REXLOG_WARN("[body]   in the contact of kinds {} and {} (parts {} {}): point {} {} {}, normal {} {} {}, along {} {} {}, depth {}, "
              "speed {}, time {}, bounce {}, friction {}, limit {}",
              REX_LOAD_U32(REX_LOAD_U32(c) + kKind), REX_LOAD_U32(REX_LOAD_U32(c + 4) + kKind), int32_t(REX_LOAD_U32(c + 92)), int32_t(REX_LOAD_U32(c + 96)),
              point[0], point[1], point[2], normal[0], normal[1], normal[2], along[0], along[1], along[2], Float(base, c + 80),
              Float(base, c + 84), Float(base, c + 88), t_contact.bounce, t_contact.friction, t_contact.limit);
}

// A vector the game gives an object; false: it is broken and must not get there.
bool Whole(uint8_t* base, uint32_t object, uint32_t vector, const char* what, uint32_t from, bool turn = false) {
  float v[4];
  Vector(base, vector, v);
  if (turn ? SaneTurn(v) : SaneVector(v)) return true;
  if (!On()) return true;
  if (Loud()) {
    REXLOG_WARN("[body] object {:08X} (kind {}): {} {} {} {} {} from {:08X} left out", object, REX_LOAD_U32(object + kKind), what,
                v[0], v[1], v[2], v[3], from);
    LogContact(base);
  }
  return false;
}
}  // namespace

// After every change of a state (r3 object, r4 which): speed, axes, inertia.
REX_EXTERN(__imp__sub_834CBEE8);
extern "C" REX_FUNC(sub_834CBEE8) {
  const uint32_t object = ctx.r3.u32, index = ctx.r4.u32, from = uint32_t(ctx.lr);
  if (index < 3) {
    const uint32_t at = StateAt(object, index);
    const Test test = Testing();
    if (test >= Test::kPosition && test <= Test::kTurn && Unlucky(base, object, 1000))
      REX_STORE_U32(at + (test == Test::kPosition ? 0 : test == Test::kMomentum ? 16 : 48), 0x7FC00000);
    State states[3];
    Load(base, at, states[index]);
    if (On() && Check(states[index])) {
      const State was = states[index];
      int others[2], n = 0;
      for (const uint32_t slot : {kNow, kSpare, kNext})
        if (const uint32_t i = REX_LOAD_U32(object + slot); i < 3 && i != index && n < 2 && (!n || others[0] != int(i))) others[n++] = int(i);
      for (uint32_t i = 0; n < 2; ++i)
        if (i != index && (!n || others[0] != int(i))) others[n++] = int(i);
      for (const int o : others) Load(base, StateAt(object, o), states[o]);
      const uint32_t broken = Repair(states, int(index), others);
      const State& s = states[index];
      Store(base, at, s.position), Store(base, at + 16, s.momentum), Store(base, at + 32, s.spin), Store(base, at + 48, s.turn);
      if (Loud()) {
        REXLOG_WARN("[body] object {:08X} (kind {}) state {} broken ({}{}{}{}) from {:08X}: position {} {} {}, momentum {} {} {}, spin {} {} {}, "
                    "turn {} {} {} {}; put to rest at {} {} {}",
                    object, REX_LOAD_U32(object + kKind), index, broken & kPosition ? "p" : "", broken & kMomentum ? "m" : "",
                    broken & kSpin ? "s" : "", broken & kTurn ? "t" : "", from, was.position[0], was.position[1], was.position[2],
                    was.momentum[0], was.momentum[1], was.momentum[2], was.spin[0], was.spin[1], was.spin[2], was.turn[0], was.turn[1],
                    was.turn[2], was.turn[3], s.position[0], s.position[1], s.position[2]);
        LogContact(base);
      }
    }
  }
  __imp__sub_834CBEE8(ctx, base);
}

// An impulse (r4 point, r5 impulse, r6 which state).
REX_EXTERN(__imp__sub_834CC168);
extern "C" REX_FUNC(sub_834CC168) {
  const uint32_t object = ctx.r3.u32, from = uint32_t(ctx.lr);
  if (Testing() == Test::kImpulse && Unlucky(base, object, 100)) REX_STORE_U32(ctx.r5.u32, 0x7FC00000);
  if (!Whole(base, object, ctx.r4.u32, "an impulse's point", from) || !Whole(base, object, ctx.r5.u32, "an impulse", from)) return;
  if (Testing() == Test::kStats) {
    static thread_local float most_impulse = 0, most_spin = 0;
    static thread_local uint32_t calls = 0;
    float v[4], s[4];
    Vector(base, ctx.r5.u32, v);
    Vector(base, StateAt(object, ctx.r6.u32) + 32, s);
    const float a = std::hypot(v[0], v[1], v[2]) / Float(base, object + 1012), b = std::hypot(s[0], s[1], s[2]);
    if (a > most_impulse || b > most_spin || calls % 100000 == 0) {
      most_impulse = std::fmax(most_impulse, a), most_spin = std::fmax(most_spin, b);
      REXLOG_INFO("[body] {} impulses; largest {} m/s (kind {}, mass {}), most spin {}", calls, most_impulse,
                  REX_LOAD_U32(object + kKind), Float(base, object + 1012), most_spin);
    }
    ++calls;
  }
  __imp__sub_834CC168(ctx, base);
}

// Moves an object out of another it sticks in (r4 by how much, f1 when): straight into the positions of the states that
// are now and next, and sub_834CBEE8 does not run after it.
REX_EXTERN(__imp__sub_834C4EF0);
extern "C" REX_FUNC(sub_834C4EF0) {
  const uint32_t object = ctx.r3.u32;
  if (Testing() == Test::kPush && Unlucky(base, object, 20)) REX_STORE_U32(ctx.r4.u32, 0x7FC00000);
  if (Whole(base, object, ctx.r4.u32, "a push", uint32_t(ctx.lr))) __imp__sub_834C4EF0(ctx, base);
}

// The impulse of one contact (r4), for the log only.
REX_EXTERN(__imp__sub_834CAAF8);
extern "C" REX_FUNC(sub_834CAAF8) {
  t_contact = {ctx.r4.u32, float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64)};
  __imp__sub_834CAAF8(ctx, base);
  t_contact.at = 0;
}

// What the game sets by hand: r3 the object, r4 the vector.
#define GIVEN(address, what, turn)                                                          \
  REX_EXTERN(__imp__sub_##address);                                                         \
  extern "C" REX_FUNC(sub_##address) {                                                      \
    if (Whole(base, ctx.r3.u32, ctx.r4.u32, what, uint32_t(ctx.lr), turn)) __imp__sub_##address(ctx, base); \
  }

GIVEN(834CB970, "a position", false)
GIVEN(834CB990, "a spin's speed", false)
GIVEN(834CBB60, "a speed", false)
GIVEN(834CBC38, "a speed", false)
GIVEN(834D1260, "a turn", true)
GIVEN(834D12A8, "a turn", true)
