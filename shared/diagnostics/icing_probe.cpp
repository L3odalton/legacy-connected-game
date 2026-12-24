// Dev probe: every icing decision of the game with the positions behind it (NHL_ICING_LOG=1).
//   NHL_ICING_MODE=<0 off|1 touch|2 no touch|3 hybrid>  overrides the rules setting each tick
//   NHL_ICING_FORCE=<n>  every n-th release that starts a potential icing is driven down the ice,
//                        so that races happen often enough to count; the rules decide it untouched
//   NHL_ICING_DEAD=1     slows the puck once it is over the goal line, so that it stays deep
//   NHL_ICING_STOCK=1    decides hybrid races with the game's own routine (hybrid_icing.cpp)
#include <bit>
#include <cmath>
#include <cstdlib>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/gameplay/hybrid_icing.h"

namespace {
using namespace nhl::icing;

constexpr uint32_t kSettings = 0x83C1D218, kPuck = 0x83C1D274, kTeams = 0x83C1D26C;
constexpr uint32_t kSpot = 0x83C87508 + 64;

int Env(const char* name, int none) {
  const char* v = std::getenv(name);
  return v && *v ? std::atoi(v) : none;
}
bool On() { static const bool on = Env("NHL_ICING_LOG", 0) != 0; return on; }

uint32_t g_tick = 0;
int g_waiting = 0;            // an icing was called: 1 until play goes on
uint32_t g_iced_players[2][7];

float F(uint8_t* base, uint32_t a) { return std::bit_cast<float>(REX_LOAD_U32(a)); }
uint32_t Body(uint8_t* base, uint32_t object) { return Valid(object) ? REX_LOAD_U32(object + 0x20) : 0; }

std::string At(uint8_t* base, uint32_t object) {
  const uint32_t body = Body(base, object);
  if (!Valid(body)) return "none";
  return fmt::format("({:.2f},{:.2f},{:.2f})", F(base, body + 0x30), F(base, body + 0x34), F(base, body + 0x38));
}

void Players(uint8_t* base, uint32_t out[2][7]) {
  for (uint32_t t = 0; t < 2; ++t) {
    const uint32_t team = REX_LOAD_U32(kTeams + 4 * t);
    for (uint32_t i = 0; i < 7; ++i) {
      const uint32_t p = Valid(team) ? REX_LOAD_U32(team + 424 + 4 * i) : 0;
      out[t][i] = Valid(p) ? REX_LOAD_U8(p + 57) : 255;
    }
  }
}

std::string List(const uint32_t p[7]) {
  std::string s;
  for (int i = 0; i < 7; ++i) s += (i ? " " : "") + std::to_string(p[i]);
  return s;
}

// The goalie: the first of the team's players on the ice (role 1).
uint32_t Goalie(uint8_t* base, uint32_t t) {
  const uint32_t team = REX_LOAD_U32(kTeams + 4 * t);
  for (uint32_t i = 0; Valid(team) && i < 7; ++i) {
    const uint32_t p = REX_LOAD_U32(team + 424 + 4 * i);
    if (Valid(p) && REX_LOAD_U32(p + 0x28) == 1) return p;
  }
  return 0;
}

int Lock(uint8_t* base, uint32_t t) {
  const uint32_t team = REX_LOAD_U32(kTeams + 4 * t);
  return Valid(team) ? REX_LOAD_U8(team + 292) : -1;
}

// What the game's own comparison (sub_83487298) says about the current race.
const char* Stock(uint8_t* base, std::string& detail) {
  const uint32_t world = REX_LOAD_U32(kWorld), manager = Valid(world) ? REX_LOAD_U32(world + 0x1A8) : 0;
  const uint32_t ai = Valid(manager) ? REX_LOAD_U32(manager + 0x20) : 0;
  const uint32_t attack = REX_LOAD_U8(kRules + 0x3C);
  if (!Valid(ai) || REX_LOAD_U8(ai + 4) || attack > 1) return "none";
  const uint32_t e[2] = {REX_LOAD_U32(ai + 8 + 4 * attack), REX_LOAD_U32(ai + 12 - 4 * attack)};
  uint32_t player[2] = {};
  for (int i = 0; i < 2; ++i) {
    if (Valid(e[i]) && REX_LOAD_U8(e[i] + 52)) player[i] = REX_LOAD_U32(e[i] + 4);
    if (!Valid(Body(base, player[i]))) return "none";
  }
  const float zdist = F(base, 0x83C98284 + 40) * kFoot, xdist = F(base, 0x83C95E2C + 40) * kFoot;
  const int tolerance = int(REX_LOAD_U32(0x83C96758 + 40));
  const float dir = F(base, Body(base, REX_LOAD_U32(kPuck)) + 0x38) < 0 ? -1.f : 1.f;
  bool ready = false;
  for (int i = 0; i < 2; ++i) {
    const uint32_t b = Body(base, player[i]);
    ready |= F(base, b + 0x38) * dir > F(base, kGoalLine) - zdist && F(base, b + 0x30) - F(base, e[i] + 16) < xdist;
  }
  const int ta = int(REX_LOAD_U32(e[0] + 48)), td = int(REX_LOAD_U32(e[1] + 48));
  detail = fmt::format("attacker {} at {} pickup tick {}, defender {} role {} at {} pickup tick {}, tolerance {}",
                       REX_LOAD_U8(player[0] + 57), At(base, player[0]), ta, REX_LOAD_U8(player[1] + 57),
                       REX_LOAD_U32(player[1] + 0x28), At(base, player[1]), td, tolerance);
  return !ready ? "pending" : ta < td - tolerance ? "wave" : "icing";
}

void Constants(PPCContext& ctx, uint8_t* base) {
  static bool done = false;
  if (std::exchange(done, true)) return;
  REXLOG_INFO("[icing] setting {} (offside {}, +28 {}), goal line {:.3f} m, centre {:.3f}, 83C95D38 {:.3f}, 83CB7B3C {:.3f}, "
              "buffer {:.1f} ft, waive {} centre {:.1f} radius {:.1f} z {:.1f} ft, x {:.1f} z {:.1f} ft, tolerance {}, force hybrid {}",
              REX_LOAD_U32(REX_LOAD_U32(kSettings) + 16), REX_LOAD_U32(REX_LOAD_U32(kSettings) + 12),
              REX_LOAD_U32(REX_LOAD_U32(kSettings) + 28), F(base, kGoalLine), F(base, 0x83C952EC), F(base, 0x83C95D38),
              F(base, 0x83CB7B3C), F(base, 0x83C96478 + 40), REX_LOAD_U8(0x83C96FF0 + 29), F(base, 0x83C97F88 + 40),
              F(base, 0x83C97164 + 40), F(base, 0x83C982B4 + 40), F(base, 0x83C95E2C + 40), F(base, 0x83C98284 + 40),
              REX_LOAD_U32(0x83C96758 + 40), REX_LOAD_U8(0x83C95BF0 + 29));
  const PPCContext saved = ctx;
  ctx.r3.u64 = REX_LOAD_U32(kTeams);
  sub_83384428(ctx, base);
  const uint32_t side = ctx.r3.u32;
  ctx = saved;
  std::string s;
  for (uint32_t i = 0; i < 10 && Valid(side); ++i)
    s += fmt::format(" ({:.2f},{:.2f})", F(base, side + 384 + 16 * i), F(base, side + 384 + 16 * i + 8));
  REXLOG_INFO("[icing] goal area polygon:{}", s);
}

int Phase(uint8_t* base) { return REX_LOAD_U8(kPhase); }
std::string Scene(uint8_t* base) {
  const uint32_t puck = REX_LOAD_U32(kPuck);
  const uint32_t shooter = REX_LOAD_U32(kRules + 4);
  return fmt::format("puck {} last touch {} team {} role {}", At(base, puck), Valid(shooter) ? REX_LOAD_U8(shooter + 57) : 255,
                     Valid(shooter) ? REX_LOAD_U8(shooter + 48) : 255, Valid(shooter) ? REX_LOAD_U32(shooter + 40) : 255);
}
}  // namespace

// The rules' icing step, once per rules tick.
REX_EXTERN(__imp__sub_834874C0);
REX_HOOK_RAW(sub_834874C0) {
  if (!On()) return __imp__sub_834874C0(ctx, base);
  ++g_tick;
  Constants(ctx, base);
  static const int mode = Env("NHL_ICING_MODE", -1);
  if (mode >= 0) REX_STORE_U32(REX_LOAD_U32(kSettings) + 16, uint32_t(mode));
  const int before = Phase(base);
  __imp__sub_834874C0(ctx, base);
  const int after = Phase(base);
  if (before != after)
    REXLOG_INFO("[icing] tick {} step {} -> {}: {}, goalies {} {}", g_tick, before, after, Scene(base),
                At(base, Goalie(base, 0)), At(base, Goalie(base, 1)));
  // Let the puck die behind the goal line: the plain race to a deep puck, not one to a rebound.
  static const bool dead = Env("NHL_ICING_DEAD", 0) != 0;
  const uint32_t body = Body(base, REX_LOAD_U32(kPuck));
  if (dead && before == 1 && after == 2 && Valid(body))
    for (uint32_t i = 0; i < 3; ++i)
      REX_STORE_U32(body + 0x50 + 4 * i, std::bit_cast<uint32_t>(F(base, body + 0x50 + 4 * i) * (i ? .05f : .4f)));
  const bool stopped = REX_LOAD_U8(kRules + 66) != 0;
  if (g_waiting && !stopped) {
    uint32_t now[2][7];
    Players(base, now);
    REXLOG_INFO("[icing] tick {} play on: puck {}, home [{}] -> [{}], away [{}] -> [{}]", g_tick, At(base, REX_LOAD_U32(kPuck)),
                List(g_iced_players[0]), List(now[0]), List(g_iced_players[1]), List(now[1]));
    g_waiting = 0;
  }
}

// A puck released: starts a potential icing when it is behind the red line.
REX_EXTERN(__imp__sub_83475248);
REX_HOOK_RAW(sub_83475248) {
  __imp__sub_83475248(ctx, base);
  if (!On()) return;
  REXLOG_INFO("[icing] tick {} release by team {}: phase {} strength {}-{}, {}", g_tick, int8_t(REX_LOAD_U8(kRules + 93)), Phase(base),
              REX_LOAD_U32(0x83C876C4), REX_LOAD_U32(0x83C876C8), Scene(base));
  if (Phase(base) != 1) return;
  static const int force = Env("NHL_ICING_FORCE", 0);
  static int count = 0;
  const uint32_t body = Body(base, REX_LOAD_U32(kPuck));
  if (!force || ++count % force || !Valid(body)) return;
  const uint32_t team = REX_LOAD_U8(kRules + 93);
  const PPCContext saved = ctx;
  ctx.r3.u64 = team;
  sub_834020C8(ctx, base);
  const float dir = float(ctx.f1.f64);
  ctx = saved;
  // Speeds from 12 to 20 m/s, a little to either side: the race differs each time.
  const float speed = 12.f + float(count * 7 % 9), side = float(count * 5 % 7 - 3);
  REX_STORE_U32(body + 0x50, std::bit_cast<uint32_t>(side));
  REX_STORE_U32(body + 0x54, std::bit_cast<uint32_t>(1.f));
  REX_STORE_U32(body + 0x58, std::bit_cast<uint32_t>(speed * dir));
  REXLOG_INFO("[icing] tick {} driven: speed {:.0f} side {:.0f} dir {:.0f}", g_tick, speed, side, dir);
}

// A touch.
REX_EXTERN(__imp__sub_834853C8);
REX_HOOK_RAW(sub_834853C8) {
  const int before = Phase(base);
  const uint32_t by = ctx.r3.u32;
  __imp__sub_834853C8(ctx, base);
  if (On() && before)
    REXLOG_INFO("[icing] tick {} touch {} -> {} by {} team {} role {} result {}", g_tick, before, Phase(base), REX_LOAD_U8(by + 57),
                REX_LOAD_U8(by + 48), REX_LOAD_U32(by + 40), ctx.r3.u32);
}

// The wave-off for a player who can play the puck before the goal line, or a puck through the goal area.
REX_EXTERN(__imp__sub_8347FDA0);
REX_HOOK_RAW(sub_8347FDA0) {
  const int before = Phase(base);
  __imp__sub_8347FDA0(ctx, base);
  if (On() && before != Phase(base)) REXLOG_INFO("[icing] tick {} playable wave-off: {}", g_tick, Scene(base));
}

// Icing called.
REX_EXTERN(__imp__sub_83484AA0);
REX_HOOK_RAW(sub_83484AA0) {
  if (On()) {
    REXLOG_INFO("[icing] tick {} CALLED on team {}: {}", g_tick, REX_LOAD_U8(kRules + 0x3C), Scene(base));
    Players(base, g_iced_players);
    g_waiting = 1;
  }
  __imp__sub_83484AA0(ctx, base);
}

// The stoppage: which faceoff spot and who may not change.
REX_EXTERN(__imp__sub_83476510);
REX_HOOK_RAW(sub_83476510) {
  const uint32_t reason = ctx.r4.u32;
  __imp__sub_83476510(ctx, base);
  if (On())
    REXLOG_INFO("[icing] tick {} stoppage reason {}: spot words {:08X} {:08X} {:08X} {:08X}, no change home {} away {}", g_tick, reason,
                REX_LOAD_U32(kSpot), REX_LOAD_U32(kSpot + 4), REX_LOAD_U32(kSpot + 8), REX_LOAD_U32(kSpot + 12), Lock(base, 0), Lock(base, 1));
}

namespace nhl::icing {
// Called for every tick of a hybrid race with the port's decision, before it is carried out.
void LogRace(uint8_t* base, Decision ours) {
  if (!On()) return;
  std::string detail;
  const char* stock = Stock(base, detail);
  static const char* const kNames[] = {"stock", "pending", "wave", "icing"};
  REXLOG_INFO("[icing] tick {} race: port {}, original {}: puck {}, {}", g_tick, kNames[int(ours)], stock,
              At(base, REX_LOAD_U32(kPuck)), detail);
}
bool StockRace() { static const bool on = Env("NHL_ICING_STOCK", 0) != 0; return on; }
}  // namespace nhl::icing
