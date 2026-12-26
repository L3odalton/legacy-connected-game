#include "shared/diagnostics/icon_pass_driver.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/gameplay/icon_passing.h"

REX_EXTERN(__imp__sub_8342E8B0);

namespace nhl::icon_pass_driver {
namespace {
using namespace nhl::icon_passing;
constexpr uint32_t kTeams = 0x83C1D26C, kPuck = 0x83C1D274;  // objects with their body at +32, its place at +48

std::atomic<bool> g_puck{false};
std::atomic<int> g_stick{0};  // lx, ly as two bytes
std::atomic<bool> g_far{false};

struct Place { float x = 0, z = 0; };
Place At(uint8_t* base, uint32_t object) {
  const auto f = [base](uint32_t at) { const uint32_t bits = REX_LOAD_U32(at); float v; std::memcpy(&v, &bits, 4); return v; };
  const uint32_t body = object ? REX_LOAD_U32(object + 32) : 0;
  return body ? Place{f(body + 48), f(body + 56)} : Place{};
}
}  // namespace

bool On() {
  static const bool on = [] { const char* v = std::getenv("NHL_ICON_PASSING_TEST"); return v && (*v == '1' || *v == '2'); }();
  return on;
}

// 2: ordinary passes instead: RT + LB, RB + LB and RT, then RB + LB, RT + LB and RB. After a cancel the puck is still his.
static bool Cancels() {
  static const bool on = [] { const char* v = std::getenv("NHL_ICON_PASSING_TEST"); return v && *v == '2'; }();
  return on;
}

// Where the puck went within a second of a kick, against the way to the chosen teammate.
static Place g_kick_from, g_kick_to;
static int g_kick_ticks = 0;

void Kicked(uint8_t* base, uint32_t passer, uint32_t mate) {
  if (g_kick_ticks) return;
  g_kick_from = At(base, passer), g_kick_to = At(base, mate), g_kick_ticks = 1;
}

static void FollowKick(uint8_t* base) {
  if (!g_kick_ticks) return;
  const Place puck = At(base, REX_LOAD_U32(kPuck));
  const float x = puck.x - g_kick_from.x, z = puck.z - g_kick_from.z, d = std::hypot(x, z);
  if (d < 4 && ++g_kick_ticks < 60) return;
  g_kick_ticks = 0;
  const float tx = g_kick_to.x - g_kick_from.x, tz = g_kick_to.z - g_kick_from.z;
  const float off = std::abs(std::atan2(tx * z - tz * x, tx * x + tz * z)) * 57.29578f;
  REXLOG_INFO("[icon-test] the kicked puck is {:.1f} m away, {:.0f} degrees off the chosen one at {:.1f} m", d, off, std::hypot(tx, tz));
}

void Look(uint8_t* base, uint32_t position, bool has_puck) {
  FollowKick(base);
  g_puck.store(has_puck);
  uint32_t me = 0;
  for (uint32_t team = 0; team < 2 && !me; ++team)
    if (const uint32_t players = REX_LOAD_U32(kTeams + 4 * team))
      for (uint32_t i = 1; i < 7; ++i)
        if (const uint32_t p = REX_LOAD_U32(players + 424 + 4 * i); p && REX_LOAD_U8(p + 556) == position) me = p;
  if (!me || has_puck) return g_stick.store(0);
  const Place from = At(base, me), to = At(base, REX_LOAD_U32(kPuck));
  const float dx = to.x - from.x, dz = to.z - from.z, d = std::hypot(dx, dz);
  // How the stick maps to the rink depends on the camera: the way that brings him nearer is kept.
  static int way = 0, ticks = 0;
  static float start = 0;
  static uint32_t who = 0;
  if (who != me || ++ticks >= 30) {
    if (who == me && d > 3 && d > start - 1) way = (way + 1) % 8;
    who = me, start = d, ticks = 0;
  }
  float x = (way & 1 ? -dx : dx), y = (way & 2 ? -dz : dz);
  if (way & 4) std::swap(x, y);
  const float k = d > 0.01f ? 120 / d : 0;
  g_stick.store(int(uint8_t(int8_t(x * k))) << 8 | uint8_t(int8_t(y * k)));
  g_far.store(d > 8);
}

// With the puck: A, B, X, Y in turn, tapped and held by turns, then one ordinary pass. The pad is captured more
// often than the simulation takes it: by the clock.
void Play(uint8_t* base, uint32_t pad) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point start{};
  static bool passing = false;
  static int turn = 0;
  const auto now = Clock::now();
  uint16_t buttons = REX_LOAD_U16(pad);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
  if (!passing) {
    if (!g_puck.load()) {
      const int stick = g_stick.load();
      REX_STORE_U8(pad + 3, uint8_t(stick >> 8));
      REX_STORE_U8(pad + 4, uint8_t(stick));
      // Far from it: switch to the nearest skater now and then.
      if (g_far.load() && now.time_since_epoch() / std::chrono::milliseconds(1) % 1500 < 80) buttons |= kTrigger;
      REX_STORE_U16(pad, buttons);
      return;
    }
    passing = true, start = now;
    return;
  }
  if (Cancels()) {
    const bool cancel = turn % 3 < 2, saucer = turn % 6 == 1 || turn % 6 == 3 || turn % 6 == 5;
    buttons &= ~(kFaces | kTrigger | kLB | 0x2);
    if (ms >= 100 && ms < 600) buttons |= saucer ? 0x2 : kTrigger;
    if (cancel && ms >= 300 && ms < 400) buttons |= kLB;
    static int begun = -1;
    if (ms >= 100 && begun != turn) {
      begun = turn;
      REXLOG_INFO("[cancel-test] begins");
    }
    if (ms >= 950) {
      REXLOG_INFO("[cancel-test] turn {}: {}{}, puck {}", turn, saucer ? "RB" : "RT", cancel ? " + LB" : "", g_puck.load() ? "kept" : "gone");
      passing = false, ++turn;
    }
    REX_STORE_U16(pad, buttons);
    return;
  }
  constexpr uint16_t kOrder[] = {kA, kB, kX, kY};
  buttons &= ~(kFaces | kTrigger | kLB);
  const int kind = turn % 9;
  const bool plain = kind == 8, held = (kind ^ kind >> 2) & 1;
  if (ms >= 150 && ms < (plain ? 500 : 1100)) buttons |= kTrigger;  // stays down after the icon's pass
  if (!plain && ms >= 450 && ms < (held ? 950 : 550)) buttons |= kOrder[kind % 4];
  static int told = -1;
  if (ms >= 300 && told != turn) {
    told = turn;
    REXLOG_INFO("[icon-test] turn {}: {}", turn, plain ? "ordinary pass" : "the icons are up");
  }
  if (ms >= 1300) passing = false, ++turn;
  REX_STORE_U16(pad, buttons);
}

void Tape(uint8_t* base, uint32_t tick, uint32_t position, uint32_t pad) {
  struct Entry { uint32_t tick, position; uint8_t bytes[12]; };
  static FILE* const record = [] { const char* v = std::getenv("NHL_ICON_PASSING_RECORD"); return v && *v ? std::fopen(v, "wb") : nullptr; }();
  static const auto replay = [] {
    std::map<std::pair<uint32_t, uint32_t>, Entry> pads;
    const char* v = std::getenv("NHL_ICON_PASSING_REPLAY");
    if (FILE* f = v && *v ? std::fopen(v, "rb") : nullptr) {
      for (Entry e; std::fread(&e, sizeof e, 1, f) == 1;) pads.try_emplace({e.tick, e.position}, e);
      std::fclose(f);
      REXLOG_INFO("[icon-test] replays {} pads", pads.size());
    }
    return pads;
  }();
  if (record) {
    Entry e{tick, position};
    std::memcpy(e.bytes, base + pad, 12);
    std::fwrite(&e, sizeof e, 1, record);
    std::fflush(record);
  }
  if (replay.empty()) return;
  if (const auto it = replay.find({tick, position}); it != replay.end()) std::memcpy(base + pad, it->second.bytes, 12);
}

}  // namespace nhl::icon_pass_driver

// Every pass that leaves a stick (r3 the passer).
extern "C" REX_FUNC(sub_8342E8B0) {
  const uint32_t passer = ctx.r3.u32;
  __imp__sub_8342E8B0(ctx, base);
  if (nhl::icon_pass_driver::On() && REX_LOAD_U8(passer + 556) < 128 && (ctx.r3.u32 & 0xFF))
    REXLOG_INFO("[cancel-test] a pass left the stick");
}
