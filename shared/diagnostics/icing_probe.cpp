// Dev probe: every icing decision of the game with the positions behind it (NHL_ICING_LOG=1).
//   NHL_ICING_FORCE=<n>  every n-th release that starts a potential icing is driven down the ice, so that icings happen
//                        often enough to count; the rules decide them untouched
//   NHL_ICING_LINE=1     every release is judged as if the puck lay 1.7 m before the centre to 0.4 m past it, in turn
//   NHL_ICING_GOALIE=<n> the goalie of the team being iced is judged as if he were 1: on his way to the puck, from its
//                        crossing the goal line on, 2: on his way to the bench
#include <bit>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/diagnostics/icing_probe.h"
#include "shared/gameplay/hybrid_icing.h"

namespace {
using namespace nhl::icing;

constexpr uint32_t kPuck = 0x83C1D274;

int Env(const char* name, int none) {
  const char* v = std::getenv(name);
  return v && *v ? std::atoi(v) : none;
}
bool On() { static const bool on = Env("NHL_ICING_LOG", 0) != 0; return on; }

uint32_t g_tick = 0;
float F(uint8_t* base, uint32_t a) { return std::bit_cast<float>(REX_LOAD_U32(a)); }
uint32_t Body(uint8_t* base, uint32_t object) { return Valid(object) ? REX_LOAD_U32(object + 0x20) : 0; }

std::string At(uint8_t* base, uint32_t object) {
  const uint32_t body = Body(base, object);
  if (!Valid(body)) return "none";
  return fmt::format("({:.2f},{:.2f},{:.2f})", F(base, body + 0x30), F(base, body + 0x34), F(base, body + 0x38));
}

// The goalie: the first of the team's players on the ice (role 1).
uint32_t Keeper(uint8_t* base, uint32_t t) {
  const uint32_t team = REX_LOAD_U32(kTeams + 4 * t);
  for (uint32_t i = 0; Valid(team) && i < 7; ++i) {
    const uint32_t p = REX_LOAD_U32(team + 424 + 4 * i);
    if (Valid(p) && REX_LOAD_U32(p + 0x28) == 1) return p;
  }
  return 0;
}

int Phase(uint8_t* base) { return REX_LOAD_U8(kPhase); }
std::string Scene(uint8_t* base) {
  const uint32_t puck = REX_LOAD_U32(kPuck);
  const uint32_t shooter = REX_LOAD_U32(kRules + 4);
  return fmt::format("puck {} last touch {} team {} role {}", At(base, puck), Valid(shooter) ? REX_LOAD_U8(shooter + 57) : 255,
                     Valid(shooter) ? REX_LOAD_U8(shooter + 48) : 255, Valid(shooter) ? REX_LOAD_U32(shooter + 40) : 255);
}
}  // namespace

namespace nhl::icing_probe {
// The game's own test of the goalie: his place alone.
bool StockWaives(uint8_t* base, uint32_t goalie, float end) {
  const uint32_t body = Body(base, goalie);
  if (Phase(base) != 1 || !Valid(body) || REX_LOAD_U8(goalie + 2337)) return false;
  const float x = F(base, body + 0x30), z = F(base, body + 0x38) * end, goal = F(base, kGoalLine);
  return Square(x) + Square(z - goal + F(base, kAreaCentre) * kFoot) > Square(F(base, kAreaRadius) * kFoot) ||
         std::fabs(z) > goal + F(base, kAreaBehind) * kFoot;
}

bool Pose(uint8_t* base, uint32_t was[7]) {
  static const int staged = On() ? Env("NHL_ICING_GOALIE", 0) : 0;
  const uint32_t attack = REX_LOAD_U8(kRules + 0x3C), phase = Phase(base);
  if (!staged || attack > 1 || phase < (staged == 1 ? 2u : 1u) || phase > 2) return false;
  const uint32_t keeper = Keeper(base, 1 - attack), body = Body(base, keeper), ai = REX_LOAD_U32(REX_LOAD_U32(REX_LOAD_U32(kWorld) + 0x1A8) + 0x20);
  if (!Valid(body) || !Valid(ai)) return false;
  const float end = F(base, REX_LOAD_U32(kTeams + 4 * attack) + 196), goal = F(base, kGoalLine);
  float x = 4, z = goal - 9, vx = 2, vz = -6;  // half way out to the blue line
  if (staged == 1) {  // 4 m from his net, towards where the puck will be in a second
    const float px = F(base, ai + 0x30 + 16 * 30), pz = F(base, ai + 0x30 + 16 * 30 + 8) * end - goal, d = std::hypot(px, pz) + .01f;
    x = 4 * px / d, z = goal + 4 * pz / d, vx = 5 * px / d, vz = 5 * pz / d;
  }
  const uint32_t at[4] = {body + 0x30, body + 0x38, body + 0x50, body + 0x58};
  const float to[4] = {x, z * end, vx / 30, vz * end / 30};
  was[0] = body;
  was[5] = keeper, was[6] = REX_LOAD_U8(keeper + 2337);  // whether he is in his net
  REX_STORE_U8(keeper + 2337, 0);
  for (int i = 0; i < 4; ++i) was[i + 1] = REX_LOAD_U32(at[i]), REX_STORE_U32(at[i], std::bit_cast<uint32_t>(to[i]));
  return true;
}
void Back(uint8_t* base, const uint32_t was[7]) {
  REX_STORE_U8(was[5] + 2337, uint8_t(was[6]));
  const uint32_t at[4] = {was[0] + 0x30, was[0] + 0x38, was[0] + 0x50, was[0] + 0x58};
  for (int i = 0; i < 4; ++i) REX_STORE_U32(at[i], was[i + 1]);
}

void Step(uint8_t* base, Goalie goalie) {
  if (!On()) return;
  ++g_tick;
  static const int constants = [&] {
    REXLOG_INFO("[icing] setting {}, goal line {:.3f} m, buffer {:.1f} ft, goalie waives {}: centre {:.1f} radius {:.1f} behind {:.1f} ft",
                REX_LOAD_U32(REX_LOAD_U32(kSettings) + 16), F(base, kGoalLine), F(base, kLineBuffer), REX_LOAD_U8(kGoalieWaives),
                F(base, kAreaCentre), F(base, kAreaRadius), F(base, kAreaBehind));
    return 0;
  }();
  (void)constants;
  // The goalies' speed as read against the way they really go.
  static float was[2][2];
  static int compared = 0;
  for (uint32_t t = 0; t < 2; ++t) {
    const uint32_t b = Body(base, Keeper(base, t));
    if (!Valid(b)) continue;
    const float x = F(base, b + 0x30), z = F(base, b + 0x38), dx = (x - was[t][0]) * 30, dz = (z - was[t][1]) * 30;
    if (std::hypot(dx, dz) > .8f && std::hypot(dx, dz) < 12 && ++compared % 10 == 0)
      REXLOG_INFO("[icing] tick {} goalie of team {} at ({:.2f},{:.2f}) went ({:.2f},{:.2f}) m/s, reads ({:.2f},{:.2f})", g_tick, t, x, z,
                  dx, dz, F(base, b + 0x50) * 30, F(base, b + 0x58) * 30);
    was[t][0] = x, was[t][1] = z;
  }
  static int last = -1;
  const int phase = Phase(base);
  if (phase != 1 && phase != 2) { last = -1; return; }
  const uint32_t attack = REX_LOAD_U8(kRules + 0x3C);
  if (attack > 1) return;
  const uint32_t keeper = Keeper(base, 1 - attack), body = Body(base, keeper);
  const float end = F(base, REX_LOAD_U32(kTeams + 4 * attack) + 196);
  const bool stock = StockWaives(base, keeper, end);
  const int now = int(goalie) * 2 + stock;
  if (std::exchange(last, now) != now && Valid(body))
    REXLOG_INFO("[icing] tick {} goalie {} at {} going ({:.1f},{:.1f}), phase {}, puck {}: ours {}, the game's {}", g_tick,
                REX_LOAD_U8(keeper + 57), At(base, keeper), F(base, body + 0x50) * 30, F(base, body + 0x58) * 30, phase, At(base, REX_LOAD_U32(kPuck)),
                goalie == Goalie::Plays ? "waved off" : goalie == Goalie::Stays ? "stands" : "none", stock ? "waved off" : "stands");
}

void Stepped(uint8_t* base, uint8_t before) {
  if (On() && before != Phase(base)) REXLOG_INFO("[icing] tick {} step {} -> {}: {}", g_tick, before, Phase(base), Scene(base));
}

uint32_t Place(uint8_t* base) {
  static const bool line = On() && Env("NHL_ICING_LINE", 0) != 0;
  static int count = 0;
  const uint32_t team = REX_LOAD_U8(kRules + 93), body = Body(base, REX_LOAD_U32(kPuck));
  if (!line || team > 1 || !Valid(body)) return 0;
  const uint32_t was = REX_LOAD_U32(body + 0x38);
  const float dir = F(base, REX_LOAD_U32(kTeams + 4 * team) + 196);
  REX_STORE_U32(body + 0x38, std::bit_cast<uint32_t>((float(count++ * 5 % 22) * .1f - 1.7f) * dir));
  return was;
}

void Release(uint8_t* base, uint32_t place) {
  if (!On()) return;
  const uint32_t team = REX_LOAD_U8(kRules + 93), body = Body(base, REX_LOAD_U32(kPuck));
  if (team > 1 || !Valid(body)) return;
  const float dir = F(base, REX_LOAD_U32(kTeams + 4 * team) + 196);
  // The line as the game compares it: half the line's width and the puck's radius before the centre.
  const float needs = F(base, 0x83C952EC) - F(base, 0x83CB7B14 + 40) * F(base, 0x83C95D38) - F(base, REX_LOAD_U32(kPuck) + 28);
  REXLOG_INFO("[icing] tick {} release by team {}: at {:.3f} m, gained from {:.3f} m, strength {}-{}, phase {}", g_tick, team,
              F(base, body + 0x38) * dir, needs, REX_LOAD_U32(0x83C876C4), REX_LOAD_U32(0x83C876C8), Phase(base));
  if (place) {  // staged: not an icing to play out
    REX_STORE_U32(body + 0x38, place);
    REX_STORE_U8(kPhase, 0);
  }
  if (Phase(base) != 1) return;
  static const int force = Env("NHL_ICING_FORCE", 0);
  static int count = 0;
  if (!force || ++count % force) return;
  // Speeds from 24 to 32 m/s, a little to either side: each one differs.
  const float speed = 24.f + float(count * 7 % 9), side = float(count * 5 % 7 - 3) * 1.5f;
  REX_STORE_U32(body + 0x50, std::bit_cast<uint32_t>(side / 30));
  REX_STORE_U32(body + 0x54, std::bit_cast<uint32_t>(1.f / 30));
  REX_STORE_U32(body + 0x58, std::bit_cast<uint32_t>(speed * dir / 30));
  REXLOG_INFO("[icing] tick {} driven: speed {:.0f} side {:.1f}", g_tick, speed, side);
}
}  // namespace nhl::icing_probe

// Icing called.
REX_EXTERN(__imp__sub_83484AA0);
REX_HOOK_RAW(sub_83484AA0) {
  if (On()) {
    REXLOG_INFO("[icing] tick {} CALLED on team {}: {}", g_tick, REX_LOAD_U8(kRules + 0x3C), Scene(base));
  }
  __imp__sub_83484AA0(ctx, base);
}
