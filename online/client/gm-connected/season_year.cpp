// The season a league plays in: see season_year.h and documentation/game/season-year.md. The places that show or
// compare a year are single instructions (tools/codegen/gmc32_sites.py, stage "season").
#include "online/client/gm-connected/season_year.h"

#include "generated/default/nhllegacy_init.h"
#include "online/client/gm-connected/payroll.h"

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
constexpr uint32_t kStateToday = 0, kStateYear = 13;
constexpr uint32_t kStateSeason = 110;       // legacy-connected: the league's first autumn (the game's own end at 105)

struct Cap { int32_t year; uint32_t floor, cap, lowest, rookie; };
int32_t g_own = 0;  // the season file's
std::vector<Cap> g_caps;
std::array<uint32_t, 2> g_table;  // the floor and the cap as last read from the table

int32_t YearOf(int32_t day) {
  const int32_t z = day + 693901, era = z / 146097, doe = z - era * 146097;
  const int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  return yoe + era * 400 + (doy >= 306);
}

bool IsDay(int32_t day) { return day > 40000 && day < 73000; }  // 2009 .. 2099
}  // namespace

int32_t nhl_season_day_number(int32_t year, int32_t month0, int32_t day0) {
  // days_from_civil (Howard Hinnant), 1900-01-01 = 0.
  const int32_t m = month0 + 1, d = day0 + 1;
  const int32_t y = year - (m <= 2);
  const int32_t era = (y >= 0 ? y : y - 399) / 400;
  const int32_t yoe = y - era * 400;
  const int32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 693901;  // 693901: 1900-01-01 is day 0
}

void nhl_season_load(const std::filesystem::path& file) {
  g_own = 0;
  g_caps.clear();
  std::ifstream in(file);
  for (std::string line; std::getline(in, line);) {
    std::istringstream text(line);
    std::string name, equals;
    if (!(text >> name >> equals) || equals != "=") continue;
    if (name == "year") {
      int32_t year = 0;
      if (text >> year && year >= kFirst && year < 2100) g_own = year - kFirst;
    } else if (name == "cap") {
      Cap c{};
      if (text >> c.year >> c.floor >> c.cap >> c.lowest >> c.rookie && c.cap) g_caps.push_back(c);
    }
  }
  std::sort(g_caps.begin(), g_caps.end(), [](const Cap& a, const Cap& b) { return a.year < b.year; });
  nhl_season_k = g_own;
  if (g_own) REXLOG_INFO("[season] the season in use is {}-{:02}, {} salary caps", kFirst + g_own, (kFirst + g_own + 1) % 100, g_caps.size());
}

extern "C" void nhl_season_reset() { nhl_season_k = g_own; }

// The game mixes both kinds of year here: its data's (2015 on) and the year of a date it already has. The league's
// date tells them apart: nothing asks for a date more than a year back, and the data's years are k behind.
extern "C" uint32_t nhl_season_date_year(uint8_t* base, uint32_t year) {
  const int32_t k = nhl_season_k, y = int32_t(year);
  if (!k || y < 2010) return year;  // a birthday
  int32_t now = kFirst + k;
  if (const uint32_t calendar = REX_LOAD_U32(kCalendar)) {
    const int32_t today = int32_t(REX_LOAD_U32(calendar + 16));
    if (IsDay(today)) now = std::max(now, YearOf(today));
  }
  return y < now - 1 ? year + k : year;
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
  const int32_t today = state(kStateToday, 0, 0), year = state(kStateYear, 0, kFirst);
  int32_t k = g_own;
  if (named >= kFirst && named < 2100) {
    k = named - kFirst;
  } else if (IsDay(today)) {
    // A league from before the season file, or of another season: its date says how far it is from its own count.
    // The date turns the year in January and the count in summer.
    const int32_t apart = YearOf(today) - year;
    k = apart <= 1 ? 0 : (apart == g_own || apart == g_own + 1) ? g_own : apart;
  }
  static int32_t logged_k = -1, logged_year = 0;
  if (k != logged_k || year != logged_year)
    REXLOG_INFO("[season] the league plays {}-{:02} (state 110: {}, day {}, the game's season {})", kFirst + k,
                (kFirst + k + 1) % 100, named, today, year);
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
  if (g_caps.empty() || year < g_caps.front().year) return false;
  const Cap& c = g_caps[std::min<size_t>(year - g_caps.front().year, g_caps.size() - 1)];
  const uint32_t value = row == 0 ? c.floor : row == 1 ? c.cap : row == 3 ? c.lowest : row == 4 ? c.rookie : 0;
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
