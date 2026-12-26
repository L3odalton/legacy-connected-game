// The season a league plays in: see season_year.h and documentation/game/season-year.md. The places that show or
// compare a year are single instructions (tools/codegen/gmc32_sites.py, stage "season").
#include "online/client/gm-connected/season_year.h"

#include "generated/default/nhllegacy_init.h"
#include "online/client/gm-connected/payroll.h"
#include "online/client/gm-connected/season_count.h"

#include <rex/logging.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

extern "C" int32_t nhl_season_k = 0;

namespace {
constexpr int32_t kFirst = 2015;             // the game's first season
constexpr uint32_t kCalendar = 0x83BDC000;   // the league calendar (sub_82AF8BF0): today's day number at +16
constexpr uint32_t kStates = 0x83BD7914;     // the league states' manager
constexpr uint32_t kStateToday = 0, kStatePhase = 2, kStateYear = 13;
constexpr uint32_t kStateSeason = 110;       // legacy-connected: the league's first autumn (the game's own end at 105)

struct Cap { int32_t year; uint32_t floor, cap, lowest, rookie; };
int32_t g_own = 0;  // the season file's
std::vector<Cap> g_caps;
nhl_season_rules g_rules;
std::array<uint32_t, 2> g_table;  // the floor and the cap as last read from the table

bool IsDay(int32_t day) { return day > 40000 && day < 73000; }  // 2009 .. 2099
}  // namespace

int32_t nhl_season_day_number(int32_t year, int32_t month0, int32_t day0) { return nhl::season::DayNumber(year, month0, day0); }

const nhl_season_rules& nhl_season_rule() { return g_rules; }

void nhl_season_load(const std::filesystem::path& file) {
  g_own = 0;
  g_rules = {};
  g_caps.clear();
  std::ifstream in(file);
  for (std::string line; std::getline(in, line);) {
    std::istringstream text(line);
    std::string name, equals;
    if (!(text >> name >> equals) || equals != "=") continue;
    if (name == "year") {
      int32_t year = 0;
      if (text >> year && year >= kFirst && year < 2100) g_own = year - kFirst;
    } else if (name == "rule") {
      std::string rule;
      if (text >> rule && rule == "hybrid_icing") g_rules.hybrid_icing = true;
      else REXLOG_INFO("[season] this game does not know the rule {}", rule);
    } else if (name == "cap") {
      Cap c{};
      if (text >> c.year >> c.floor >> c.cap >> c.lowest >> c.rookie && c.cap) g_caps.push_back(c);
    }
  }
  std::sort(g_caps.begin(), g_caps.end(), [](const Cap& a, const Cap& b) { return a.year < b.year; });
  nhl_season_k = g_own;
  if (g_own) REXLOG_INFO("[season] the season in use is {}-{:02}, {} salary caps, icing by {} rule", kFirst + g_own,
                         (kFirst + g_own + 1) % 100, g_caps.size(), g_rules.hybrid_icing ? "the NHL's" : "the game's own");
}

// A new league, and the screens before it, take the cap from the defaults sub_82B5FAD8 reads from the table (0x83A15268
// floor and cap, 0x83BDC294 lowest, 0x83BDC290 rookie). The game fills them at the start and when a league is closed,
// then still with the closed league's year: another season's career would leave its cap to the next league.
REX_EXTERN(sub_82B5FAD8);
void nhl_season_reset(PPCContext& ctx, uint8_t* base) {
  constexpr uint32_t kDefaults = 0x83A15268, kLowest = 0x83BDC294;
  const int32_t was_k = nhl_season_k;
  nhl_season_k = g_own;
  const uint32_t was = REX_LOAD_U32(kDefaults + 4);
  if (!was) return;  // the game has not started that far
  PPCContext call = ctx;
  call.r1.u64 = ctx.r1.u32 - 0x100;
  REX_STORE_U32(call.r1.u32, ctx.r1.u32);
  sub_82B5FAD8(call, base);
  if (g_own || was_k)
    REXLOG_INFO("[season] a mode opens: {}-{:02}, salary cap {} to {}, lowest salary {} (the last league's year: {}, cap {})",
                kFirst + g_own, (kFirst + g_own + 1) % 100, REX_LOAD_U32(kDefaults), REX_LOAD_U32(kDefaults + 4),
                REX_LOAD_U32(kLowest), kFirst + was_k, was);
}

extern "C" uint32_t nhl_season_date_year(uint8_t* base, uint32_t year) {
  if (!nhl_season_k) return year;
  const uint32_t calendar = REX_LOAD_U32(kCalendar);
  const int32_t today = calendar ? int32_t(REX_LOAD_U32(calendar + 16)) : 0;
  return uint32_t(nhl::season::DateYear(int32_t(year), nhl_season_k, IsDay(today) ? today : 0));
}

REX_EXTERN(sub_82A22190);

void nhl_season_league(PPCContext& ctx, uint8_t* base, uint32_t league, bool gm_connected) {
  nhl_payroll_reset();
  const uint32_t states = REX_LOAD_U32(kStates);
  if (!league || !states) return;
  // sub_82A22190(r3 = manager, state, out, league, tier, team): 1 when the league has that state.
  const auto state = [&](uint32_t type, uint32_t of, uint32_t missing) {
    PPCContext call = ctx;
    call.r1.u64 = ctx.r1.u32 - 0x100;
    const uint32_t out = call.r1.u32 + 0x80;
    REX_STORE_U32(call.r1.u32, ctx.r1.u32);
    REX_STORE_U32(out, missing);
    call.r3.u64 = states;
    call.r4.u64 = type;
    call.r5.u64 = out;
    call.r6.u64 = of;
    call.r7.u64 = 0;
    call.r8.u64 = 0;
    sub_82A22190(call, base);
    return (call.r3.u32 & 0xFF) ? int32_t(REX_LOAD_U32(out)) : int32_t(missing);
  };
  const int32_t named = gm_connected ? state(kStateSeason, REX_LOAD_U32(league + 4), 0) : 0;
  const int32_t today = state(kStateToday, 0, 0), year = state(kStateYear, 0, kFirst), phase = state(kStatePhase, 0, 0);
  int32_t k = g_own;
  if (named >= kFirst && named < 2100) {
    k = named - kFirst;
  } else if (IsDay(today)) {
    k = nhl::season::Offset(today, year, phase);  // whatever season file is installed now
  }
  static int32_t logged_k = -1, logged_year = 0;
  if (k != logged_k || year != logged_year)
    REXLOG_INFO("[season] the league began in {}-{:02} (state 110: {}, day {}, phase {}, the game's season {})", kFirst + k,
                (kFirst + k + 1) % 100, named, today, phase, year);
  logged_k = k;
  logged_year = year;
  nhl_season_k = k;
}

// sub_82BBCAE8(r3 = the salary cap table, r4 = row, r5 = season from 0): dollars, the floor (row 0) or the cap (1).
// sub_82BBCBB8 has the same arguments for the lowest salary (3) and a rookie's highest (4). The season file has the
// real ones.
namespace {
bool RealFigure(PPCContext& ctx, uint32_t row, int32_t season) {
  const int32_t year = kFirst + nhl_season_k + std::max(season, 0);
  const Cap* c = nhl::season::CapOf(g_caps, year);
  if (!c) return false;
  const uint32_t value = row == 0 ? c->floor : row == 1 ? c->cap : row == 3 ? c->lowest : row == 4 ? c->rookie : 0;
  if (value) ctx.r3.u64 = value;
  return true;
}
}  // namespace
REX_EXTERN(__imp__sub_82BBCAE8);
extern "C" REX_FUNC(sub_82BBCAE8) {
  const uint32_t row = ctx.r4.u32;
  const int32_t season = ctx.r5.s32;
  __imp__sub_82BBCAE8(ctx, base);
  if (RealFigure(ctx, row, season) && row < 2) g_table[row] = ctx.r3.u32;
}
REX_EXTERN(__imp__sub_82BBCBB8);
extern "C" REX_FUNC(sub_82BBCBB8) {
  const uint32_t row = ctx.r4.u32;
  const int32_t season = ctx.r5.s32;
  __imp__sub_82BBCBB8(ctx, base);
  RealFigure(ctx, row, season);
}

// sub_82AF9D58(r3 = the league calendar): the season has changed, the salary cap's settings follow. The game keeps
// its own cap when that is higher, and raises it and the floor together until every club's commitments fit under it.
// With a season's real figures the figures count; a club above them is over the cap (payroll.cpp).
REX_EXTERN(__imp__sub_82AF9D58);
REX_EXTERN(sub_82B4F338);  // announces the settings
REX_EXTERN(sub_82B57E18);  // stores them in the league's states 15 to 19
REX_EXTERN(sub_82B5F620);  // stores every club's money
REX_EXTERN(sub_82B6DF90);  // (salary cap manager, season from 0)
extern "C" REX_FUNC(sub_82AF9D58) {
  constexpr uint32_t kManager = 0x83BDC414, kSettings = 0x83A15328;
  if (!nhl_season_k || g_caps.empty()) return __imp__sub_82AF9D58(ctx, base);
  const uint32_t manager = REX_LOAD_U32(kManager), season = REX_LOAD_U32(ctx.r3.u32 + 12) - 2014;
  const auto call = [&](auto* fn, uint32_t a, uint32_t b) {
    PPCContext c = ctx;
    c.r1.u64 = ctx.r1.u32 - 0x80;
    REX_STORE_U32(c.r1.u32, ctx.r1.u32);
    c.r3.u64 = a;
    c.r4.u64 = b;
    fn(c, base);
  };
  g_table = {};
  call(sub_82B6DF90, manager, season);
  if (g_table[0] && g_table[1]) {  // it read them
    REXLOG_INFO("[season] the salary cap of {}: {} to {} (the game: {} to {}), lowest salary {}", kFirst + nhl_season_k + season,
                g_table[0], g_table[1], REX_LOAD_U32(kSettings), REX_LOAD_U32(kSettings + 4), REX_LOAD_U32(kSettings + 8));
    REX_STORE_U32(kSettings, g_table[0]);
    REX_STORE_U32(kSettings + 4, g_table[1]);
    call(sub_82B57E18, kSettings, 0);
  }
  call(sub_82B5F620, manager, 0);
  call(sub_82B4F338, manager, 0);
}
