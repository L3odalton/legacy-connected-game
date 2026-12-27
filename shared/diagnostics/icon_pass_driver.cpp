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
#include "online/client/netplay/sim_pass.h"
#include "shared/diagnostics/dev_pad.h"
#include "shared/gameplay/icon_passing.h"
#include "shared/gameplay/skater_state.h"

REX_EXTERN(__imp__sub_8342E8B0);

namespace nhl::icon_pass_driver {
namespace {
using namespace nhl::icon_passing;
constexpr uint32_t kCarrier = 0x83C85EE0, kTeams = 0x83C1D26C, kPuck = 0x83C1D274;  // objects with their body at +32, its place at +48

std::atomic<bool> g_puck{false};
std::atomic<int> g_stick{0};  // lx, ly as two bytes
std::atomic<bool> g_far{false};
std::atomic<int> g_paused{0};  // ticks of this pause

struct Place { float x = 0, z = 0; };
Place At(uint8_t* base, uint32_t object) {
  const auto f = [base](uint32_t at) { const uint32_t bits = REX_LOAD_U32(at); float v; std::memcpy(&v, &bits, 4); return v; };
  const uint32_t body = object ? REX_LOAD_U32(object + 32) : 0;
  return body ? Place{f(body + 48), f(body + 56)} : Place{};
}
}  // namespace

bool On() {
  static const bool on = [] { const char* v = std::getenv("NHL_ICON_PASSING_TEST"); return v && *v >= '1' && *v <= '5'; }();
  return on;
}

// 2: ordinary passes instead: RT + LB, RB + LB and RT, then RB + LB, RT + LB and RB. After a cancel the puck is still his.
static bool Cancels() {
  static const bool on = [] { const char* v = std::getenv("NHL_ICON_PASSING_TEST"); return v && *v == '2'; }();
  return on;
}

// 3: RT is held while he has the puck and let go in the pause (START once the icons are up, then START or A on Resume by turns). Nothing may leave when it goes on.
static bool Pauses() {
  static const bool on = [] { const char* v = std::getenv("NHL_ICON_PASSING_TEST"); return v && *v == '3'; }();
  return on;
}
// 4, 5: somebody comes on while RT is down (the header).
static int Changes() {
  static const int kind = [] { const char* v = std::getenv("NHL_ICON_PASSING_TEST"); return v && (*v == '4' || *v == '5') ? *v - '0' : 0; }();
  return kind;
}
static std::atomic<int> g_new_button{0};  // of the one who came on since the icons are up
static uint32_t g_position = 0;           // the pad's place in the lineup
static std::atomic<int> g_aimed{0};  // above 0: the icons were up a moment ago
static std::atomic<int> g_aim_ticks{0};
static std::atomic<int> g_resumed{1000};  // ticks since the pause he went into with the puck and RT

void Seen(uint16_t sent, uint16_t seen, int phase) {
  g_aim_ticks.store(phase == State::kAiming && !g_paused.load() ? g_aim_ticks.load() + 1 : 0);
  if (!g_paused.load()) g_aimed.store(phase == State::kAiming ? 6 : g_aimed.load() - 1);
  static uint16_t other = 0;
  if (const uint16_t now = sent & ~(kIcons | kLB | kTrigger); Pauses() && std::exchange(other, now) != now)
    REXLOG_INFO("[pause-test] other buttons {:04x}, pause {}, phase {}", now, g_paused.load(), phase);
  if (Pauses() && g_resumed.load() < 4) REXLOG_INFO("[pause-test] tick {} after: sent {:04x}, seen {:04x}, phase {}", g_resumed.load(), sent, seen, phase);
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

void Dealt(uint8_t* base, const Deal& before, const Deal& now) {
  const auto number = [base](uint32_t p) { return p ? int(int8_t(REX_LOAD_U8(p + 57))) : -1; };
  for (int i = 0; i < 6; ++i) {
    if (before.player[i] == now.player[i] && before.icon[i] == now.icon[i]) continue;
    REXLOG_INFO("[icon-test] place {}: player {} -> {}, button {:02x} -> {:02x}", i, number(before.player[i]), number(now.player[i]),
                before.icon[i], now.icon[i]);
    if (now.player[i] && now.icon[i]) g_new_button.store(now.icon[i]);
  }
}

// As the game changes him on the fly (sub_833FF5C0 asks for the one from the bench; TestLineChange in
// online/client/match/team_play_lines.cpp has the rest), without the way to the bench.
static void ChangeOne(PPCContext& at, uint8_t* base) {
  constexpr uint32_t kTable = 0x83C87508, kPlayers = 0x83C1D278;  // +312 on the ice, by team * 6 + slot
  static int turn = 0;
  const uint32_t team = g_position / 6, list = REX_LOAD_U32(kTeams + 4 * team);
  const uint32_t me = REX_LOAD_U32(kCarrier);
  for (int tries = 0; list && tries < 5; ++tries) {
    const uint32_t slot = 1 + uint32_t(turn++ % 5), k = team * 6 + slot, player = REX_LOAD_U32(kTable + 312 + 4 * k);
    if (!player || player == me || REX_LOAD_U32(list + 424 + 4 * slot) != player) continue;
    for (uint32_t r = 0; r < 18; ++r) {
      const uint32_t next = REX_LOAD_U32(kPlayers + 4 * (team * 20 + (r + uint32_t(turn)) % 18));
      if (!next || REX_LOAD_U32(next + 40) != 0) continue;
      bool out = false;
      for (uint32_t i = 0; i < 12; ++i) out |= REX_LOAD_U32(kTable + 312 + 4 * i) == next || REX_LOAD_U32(kTable + 216 + 4 * i) == next;
      if (out) continue;
      PPCContext c = at;
      c.r3.u64 = next, c.r4.u64 = k, c.r5.u64 = slot;
      sub_833FF5C0(c, base);
      const uint32_t mode = REX_LOAD_U32(player + 192);
      REX_STORE_U32(mode + 8, 0);
      REX_STORE_U8(mode + 12, 1);
      c = at;
      c.r3.u64 = player;
      sub_8341EFE8(c, base);
      REX_STORE_U32(kTable + 312 + 4 * k, 0);
      REXLOG_INFO("[icon-test] line change: player {} goes off for {}", int8_t(REX_LOAD_U8(player + 57)), int8_t(REX_LOAD_U8(next + 57)));
      return;
    }
  }
}

// The team's penalty being served, 0 none (shared/gameplay/skater_state.h).
static uint32_t Served(uint8_t* base, int team) {
  for (int slot = 0; slot < 18; ++slot)
    if (const uint32_t p = skaters::Penalty(team, slot); REX_LOAD_U8(p + 2)) return p;
  return 0;
}

void BeforeATick(PPCContext& ctx, uint8_t* base) {
  if (!Changes() || !REX_LOAD_U32(kPuck) || !ReadPlayState(base).live()) return;
  const int aimed = g_aim_ticks.load();
  if (Changes() == 4) {
    static bool done = false;
    if (aimed < 4) done = false;
    if (aimed >= 4 && !std::exchange(done, true)) ChangeOne(ctx, base);
    return;
  }
  const int team = int(g_position / 6);
  if (const uint32_t p = Served(base, team)) {
    if (aimed == 4) {
      REXLOG_INFO("[icon-test] the penalty ends, {} were left", REX_LOAD_U32(p + 4));
      REX_STORE_U32(p + 4, 1);
    }
    return;
  }
  static int even = 0, called = 0;  // live ticks
  if (called) {
    if (++called < 90) return;
    called = 0;
    if (!REX_LOAD_U8(skaters::kPenaltyBox + 2168)) return;
    PPCContext c = ctx;
    sub_8346F7E8(c, base);
    c.r4.u64 = 3, c.r5.u64 = 0;
    sub_83481038(c, base);
    return;
  }
  if (++even < 150) return;
  even = 0;
  static unsigned from = 0;
  const uint32_t list = REX_LOAD_U32(kTeams + 4 * uint32_t(team));
  const uint32_t player = list ? REX_LOAD_U32(list + 424 + 4 * (1 + from++ % 5)) : 0;
  if (!player || REX_LOAD_U8(player + 556) == g_position) return;
  PPCContext c = ctx;
  sub_8346F7E8(c, base);
  c.r4.u64 = player;
  sub_83488270(c, base);
  called = 1;
  REXLOG_INFO("[icon-test] a minor on player {}", int8_t(REX_LOAD_U8(player + 57)));
}

void Drawn(int icons) {
  static int pictures = 0;
  if (g_paused.load() < 15) pictures = 0;  // those of the moment before fade out
  else if (icons && ++pictures == 1) REXLOG_INFO("[icon-test] ICONS IN THE PAUSE");
}

// NHL_ICON_PASSING_FEED: a loose puck comes to rest where he can take it: goalie, by the pad's goalie while
// no opponent is near; skater, beside the pad's skater.
static void Feed(uint8_t* base, uint32_t position, uint32_t me) {
  static const char what = [] { const char* v = std::getenv("NHL_ICON_PASSING_FEED"); return v ? *v : '\0'; }();
  static int loose = 0, wait = 0;
  if (!what || --wait > 0 || REX_LOAD_U32(kCarrier) || !ReadPlayState(base).live()) return void(loose = 0);
  if (++loose < (what == 'g' ? 5 : 20)) return;
  loose = 0;
  const uint32_t players = REX_LOAD_U32(kTeams + 4 * (position / 6)), keeper = players ? REX_LOAD_U32(players + 424) : 0;
  const uint32_t to = what == 'g' ? keeper : me;
  const uint32_t puck = REX_LOAD_U32(kPuck), body = puck ? REX_LOAD_U32(puck + 32) : 0;
  if (!to || !body) return;
  const Place at = At(base, to);
  static int turn = 0;
  if (what == 'g') {  // with an opponent near he covers it
    const uint32_t others = REX_LOAD_U32(kTeams + 4 * (1 - position / 6));
    for (uint32_t i = 1; others && i < 7; ++i)
      if (const uint32_t p = REX_LOAD_U32(others + 424 + 4 * i))
        if (const Place o = At(base, p); std::hypot(o.x - at.x, o.z - at.z) < 14) return;
  }
  const auto put = [&](uint32_t where, float v) { uint32_t bits; std::memcpy(&bits, &v, 4); REX_STORE_U32(where, bits); };
  if (what == 'g')
    switch (turn++ % 3) {  // beside him, in front of him, behind his net (the goal lines are 27.1 m from the centre)
      case 0: put(body + 48, at.x + 1.2f), put(body + 56, at.z); break;
      case 1: put(body + 48, at.x), put(body + 56, at.z - std::copysign(2.0f, at.z)); break;
      default: put(body + 48, 1.0f), put(body + 56, std::copysign(28.6f, at.z));
    }
  else
    put(body + 48, at.x + 0.8f), put(body + 56, at.z);
  for (const uint32_t v : {80, 84, 88}) put(body + v, 0);
  wait = what == 'g' ? 120 : 60;
  REXLOG_INFO("[icon-test] the puck lies ready");
}

void Look(uint8_t* base, uint32_t position, bool has_puck, bool paused) {
  g_position = position;
  if (paused && has_puck && g_paused.load() == 15) REXLOG_INFO("[icon-test] paused with the puck");
  if (Pauses()) {
    static bool aimed = false;
    if (paused && g_paused.load() == 0) aimed = has_puck && g_aimed.load() > 0;
    if (!paused && g_paused.load() > 30 && aimed) {
      g_resumed.store(0);
      REXLOG_INFO("[pause-test] it goes on");
    } else if (g_resumed.load() < 1000 && g_resumed.fetch_add(1) == 45) {
      REXLOG_INFO("[pause-test] a second and a half later: puck {}", has_puck ? "kept" : "gone");
    }
  }
  g_paused.store(paused ? g_paused.load() + 1 : 0);
  if (paused) return;
  FollowKick(base);
  const uint32_t carrier = REX_LOAD_U32(kCarrier);
  static uint32_t held_by = 0, state = 0;
  const uint32_t now = carrier ? REX_LOAD_U32(carrier + 2928) : 0;
  if ((carrier != held_by || now != state) && carrier && REX_LOAD_U32(carrier + 40) == 1)
    REXLOG_INFO("[icon-test] a goalie has the puck: place {} (the pad's {}), state {}", REX_LOAD_U8(carrier + 556), position, REX_LOAD_U32(carrier + 2928));
  held_by = carrier, state = now;
  g_puck.store(has_puck);
  uint32_t me = 0;
  for (uint32_t team = 0; team < 2 && !me; ++team)
    if (const uint32_t players = REX_LOAD_U32(kTeams + 4 * team))
      for (uint32_t i = 1; i < 7; ++i)
        if (const uint32_t p = REX_LOAD_U32(players + 424 + 4 * i); p && REX_LOAD_U8(p + 556) == position) me = p;
  Feed(base, position, me);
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

// With the puck: A, B, X, Y, RB in turn, tapped and held by turns, then one ordinary pass. The pad is captured more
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
  if (Pauses()) {
    if (!g_paused.load()) buttons &= ~(kIcons | kLB);
    buttons &= ~kTrigger;
    // RT goes down a moment after he got the puck, let go 0.1 to 0.7 s into the pause.
    static int pause = 0;
    static bool was = false;
    if (const bool now_paused = g_paused.load() > 0; std::exchange(was, now_paused) != now_paused && now_paused) ++pause;
    constexpr uint16_t kPadStart = 0x10, kPadA = 0x1000;
    static int tapped = 0;  // what of this pause: 0 nothing, 1 START into it, 2 out of it, 3 START as A did nothing
    const int stage = tapped;
    if (!g_paused.load() && g_aim_ticks.load() > 12 && tapped != 1) tapped = 1;
    if (g_paused.load() > 60 && tapped < 2) tapped = 2;
    if (g_paused.load() > 120 && tapped < 3) tapped = 3;
    if (!g_paused.load() && tapped > 1) tapped = 0;
    if (tapped && tapped != stage) {
      const uint16_t press = tapped == 2 && pause % 2 ? kPadA : kPadStart;
      REXLOG_INFO("[pause-test] presses {}", press == kPadA ? "A" : "START");
      dev_pad::Tap(press);
    }
    if (g_paused.load() ? g_paused.load() < 3 + pause % 4 * 6 : g_puck.load() && ms > 300 && g_resumed.load() > 60) buttons |= kTrigger;
    REX_STORE_U16(pad, buttons);
    if (!g_paused.load() && !g_puck.load()) passing = false;
    return;
  }
  if (Cancels()) {
    const bool cancel = turn % 3 < 2, saucer = turn % 6 == 1 || turn % 6 == 3 || turn % 6 == 5;
    buttons &= ~(kIcons | kLB | kTrigger);
    if (ms >= 100 && ms < 600) buttons |= saucer ? kRB : kTrigger;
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
  if (Changes()) {  // RT stays down until somebody came on, then his button
    buttons &= ~(kIcons | kLB | kTrigger);
    static Clock::time_point came{};
    static uint16_t button = 0;
    if (ms < 150) button = 0, g_new_button.store(0);
    if (const int now_on = g_new_button.exchange(0)) button = uint16_t(now_on), came = now;
    const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(now - came).count();
    if (ms >= 150) buttons |= kTrigger;
    if (button && since >= 200 && since < 330) buttons |= button;
    if (!g_puck.load() || (button && since > 900) || ms > 6000) passing = false;
    REX_STORE_U16(pad, passing ? buttons : uint16_t(buttons & ~kTrigger));
    return;
  }
  constexpr uint16_t kOrder[] = {kA, kB, kX, kY, kRB};
  buttons &= ~(kIcons | kLB | kTrigger);
  const int kind = turn % 11;
  const bool plain = kind == 10, held = kind & 1;
  if (ms >= 150 && ms < (plain ? 500 : 1100)) buttons |= kTrigger;  // stays down after the icon's pass
  if (!plain && ms >= 450 && ms < (held ? 950 : 550)) buttons |= kOrder[kind % 5];
  static int gone = -1;
  if (!plain && ms >= (held ? 950 : 550) && gone != turn) {
    gone = turn;
    REXLOG_INFO("[icon-test] the button is let go");
  }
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
  const uint32_t passer = ctx.r3.u32, type = ctx.r6.u32, saucers = REX_LOAD_U32(0x83C8CDFC);
  __imp__sub_8342E8B0(ctx, base);
  if (nhl::icon_pass_driver::On() && REX_LOAD_U8(passer + 556) < 128 && (ctx.r3.u32 & 0xFF))
    REXLOG_INFO("[cancel-test] a pass left the stick, {} ticks after a pause, type {}, the game's own saucers {}",
                nhl::icon_pass_driver::g_paused.load() ? 0 : nhl::icon_pass_driver::g_resumed.load(), type, saucers);  // 0 too: it runs again, the pads do not know yet
}
