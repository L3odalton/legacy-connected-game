// The salary cap in a season with real figures: see documentation/game/season-year.md, "Payroll against the real
// limits". Everything here acts only while nhl_season_k is set; with the game's own season the game decides alone.
#include "online/client/gm-connected/payroll.h"

#include "generated/default/nhllegacy_init.h"
#include "online/client/gm-connected/gmc32.h"
#include "online/client/gm-connected/season_year.h"

#include <rex/logging.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <initializer_list>

REX_EXTERN(sub_82AF8BF0);  // -> the league calendar: +12 the season on the game's count, +16 today
REX_EXTERN(sub_82AF9928);  // (calendar, tier) -> the phase of the league's year
REX_EXTERN(sub_82975100);  // -> a flag of the league that sub_8293F5A8 hands to the check too (its meaning is not read)
REX_EXTERN(sub_82B63C38);  // (manager, trade, team, sub_82975100() ? 0 : 1, 0) -> what the trade does to the team
REX_EXTERN(sub_82B28010);  // (calendar, team, 0) -> whether a player manages the team
REX_EXTERN(sub_82B57CC0);  // (&settings, club, &today): books the days paid since the last call
REX_EXTERN(sub_82B5F038);  // (&settings, club, &today) -> the season's payroll
REX_EXTERN(sub_82B5F478);  // (manager, team) -> the club's money
REX_EXTERN(sub_82B65790);  // (the cap's other user, team, payroll, 1, 0) -> payroll
REX_EXTERN(sub_82B80210);  // (list) -> the most players a club may have
REX_EXTERN(sub_82B94050);  // (list) -> skaters who are hurt
REX_EXTERN(sub_82B940B0);  // goalies who are hurt
REX_EXTERN(sub_82B94200);  // skaters who can play
REX_EXTERN(sub_82B94260);  // goalies who can play

namespace {
constexpr uint32_t kManager = 0x83BDC414, kCapUser = 0x83BDC418;
constexpr uint32_t kSettings = 0x83A15328;  // {floor, cap, lowest salary, a rookie's highest, first day, last day, days}
constexpr uint32_t kCapInUse = 0x83A14D82;
constexpr uint32_t kSlack = 4000;           // the game's: salaries are in steps of 5000
constexpr uint32_t kAbove = 3004000;        // a club's yearly salaries may never be this much over the cap
constexpr uint32_t kHighest = 3124 * 65536 + 40536;
constexpr uint32_t kEmergency = 100000;     // an emergency call-up's salary: at most the lowest and this
constexpr uint32_t kClubCheck = 0x82B5FA48, kDealCheck = 0x82B636D4;  // sub_82B5F0E0's callers
constexpr uint32_t kAddOnAdvance = 0x82BEF0E0, kFinishRecount = 0x829D1CD8;

template <typename Fn>
uint32_t Call(PPCContext& ctx, uint8_t* base, Fn* fn, std::initializer_list<uint32_t> args) {
  PPCContext call = ctx;
  call.r1.u64 = ctx.r1.u32 - 0x80;
  REX_STORE_U32(call.r1.u32, ctx.r1.u32);
  PPCRegister* const regs[] = {&call.r3, &call.r4, &call.r5, &call.r6, &call.r7};
  size_t i = 0;
  for (const uint32_t a : args) regs[i++]->u64 = a;
  fn(call, base);
  return call.r3.u32;
}

struct Day { uint32_t calendar, today; int32_t phase, season; };
Day Now(PPCContext& ctx, uint8_t* base) {
  Day d{};
  d.calendar = Call(ctx, base, sub_82AF8BF0, {});
  if (!d.calendar) return d;
  d.today = REX_LOAD_U32(d.calendar + 16);
  d.season = int32_t(REX_LOAD_U32(d.calendar + 12)) - 2015;
  d.phase = int32_t(Call(ctx, base, sub_82AF9928, {d.calendar, 0}));
  return d;
}

// From July 1 (phase 7) to the season's first day a club may be 10% over the cap. Phase 1 is a new league before its
// season. The first day is the first game's offline; online it is the start of the first schedule period, and in later
// seasons the season change on October 1, where phase 2 begins too.
bool Summer(uint8_t* base, const Day& d) {
  return d.phase == 7 || d.phase == 8 || d.phase == 1 || (d.phase == 2 && d.today < REX_LOAD_U32(kSettings + 16));
}
uint32_t Ceiling(uint8_t* base, const Day& d) {
  const uint32_t cap = REX_LOAD_U32(kSettings + 4);
  return Summer(base, d) ? cap + cap / 10 : cap;
}

// The computer's clubs plan with the cap itself in summer too: nobody would bring them under it before the season.
bool Managed(PPCContext& ctx, uint8_t* base, const Day& d, uint32_t team) {
  return d.calendar && (Call(ctx, base, sub_82B28010, {d.calendar, team, 0}) & 0xFF);
}
uint32_t CeilingOf(PPCContext& ctx, uint8_t* base, const Day& d, uint32_t team) {
  return Summer(base, d) && !Managed(ctx, base, d, team) ? REX_LOAD_U32(kSettings + 4) : Ceiling(base, d);
}

// Whether a club may stand over the cap: a league's first season has the real clubs' rosters, with the players they
// have on long-term injured reserve. Later seasons ask a general manager for the cap from the first game on, as the game
// itself does; the computer's clubs play, with no more room than any club over the cap has.
bool MayBeOver(PPCContext& ctx, uint8_t* base, const Day& d, uint32_t team) {
  return d.season <= 0 || d.phase < 2 || d.phase > 4 || Summer(base, d) || !Managed(ctx, base, d, team);
}

// The yearly salaries a club had before its general manager began to move players: what an over-the-cap club may not
// go above. Known from the first recount on; the game's own recounts (trades, signings, an advance) renew it.
std::array<std::atomic<uint32_t>, 64> g_before;
std::atomic<uint32_t>* Before(uint32_t team) { return team < g_before.size() ? &g_before[team] : nullptr; }

thread_local uint32_t g_asker = 0, g_team = ~0u;  // of the club check
thread_local uint32_t g_finish = 0;               // Roster Moves is closing: its roster service
thread_local bool g_moving = false;               // a recount between two moves
thread_local uint32_t g_call_up = ~0u;            // the team a call-up is asked for
thread_local uint32_t g_trader = ~0u;             // the team a trade is asked for

struct Bench { uint32_t skaters, goalies, hurt_skaters, hurt_goalies; };
Bench BenchOf(PPCContext& ctx, uint8_t* base, uint32_t list) {
  if (!list || !REX_LOAD_U32(list + 12)) return {99, 99, 0, 0};
  return {Call(ctx, base, sub_82B94200, {list}), Call(ctx, base, sub_82B94260, {list}),
          Call(ctx, base, sub_82B94050, {list}), Call(ctx, base, sub_82B940B0, {list})};
}

void Report(uint32_t team, const char* what, uint32_t payroll, uint32_t yearly, uint32_t highest, uint32_t lowest,
            uint32_t players, uint32_t ceiling, const Day& d, uint32_t result) {
  static std::array<std::atomic<uint64_t>, 64> last;
  if (team >= last.size()) return;
  const uint64_t now = uint64_t(yearly) << 20 ^ uint64_t(ceiling) << 8 ^ uint64_t(players) << 4 ^ result ^ uint64_t(d.phase) << 60;
  if (last[team].exchange(now) == now) return;
  REXLOG_INFO("[payroll] {} {}: {} players, payroll {}, yearly {}, highest {}, lowest {}, ceiling {}, season {} phase {} day {} -> {}",
              what, team, players, payroll, yearly, highest, lowest, ceiling, d.season, d.phase, d.today, result);
}
}  // namespace

void nhl_payroll_reset() {
  for (auto& b : g_before) b = 0;
}

void nhl_payroll_recounted(PPCContext& ctx, uint8_t* base, uint32_t team, uint32_t caller, uint32_t yearly_before) {
  std::atomic<uint32_t>* before = Before(team);
  if (!before || !nhl_season_k) return;
  if (!g_moving && caller != kFinishRecount) {
    *before = REX_LOAD_U32(Call(ctx, base, sub_82B5F478, {REX_LOAD_U32(kManager), team}) + 4);
  } else if (!*before) {
    *before = yearly_before;
  }
}

// sub_82B5F0E0(r3 = &the cap's settings, r4 = a club's money, r5 = the club's players, r6 = &today): what is wrong with
// it: 0 nothing, 1 over the cap, 2 under the floor, 3 a player above a fifth of the cap, 4 one below the lowest salary,
// 5 two at a fifth of the cap, 6 too many players. Asked about a club as it is (sub_82B5F9B0) and as a deal would leave
// it (sub_82B62F70, which lets a 1 pass when the club's salaries do not rise).
//
// A club as it is: the floor and the lowest salary keep nobody from playing, and neither does the cap where MayBeOver
// says so.
// A deal: no more than the cap, a tenth more in summer; the floor and the lowest salary count only against a deal that
// makes them worse.
REX_EXTERN(__imp__sub_82B5F0E0);
extern "C" REX_FUNC(sub_82B5F0E0) {
  const uint32_t caller = uint32_t(ctx.lr);
  if (!nhl_season_k || !REX_LOAD_U8(kCapInUse) || (caller != kClubCheck && caller != kDealCheck))
    return __imp__sub_82B5F0E0(ctx, base);
  const uint32_t settings = ctx.r3.u32, club = ctx.r4.u32, list = ctx.r5.u32, today = ctx.r6.u32;
  Call(ctx, base, sub_82B57CC0, {settings, club, today});
  const uint32_t payroll = Call(ctx, base, sub_82B5F038, {settings, club, today});
  const uint32_t yearly = REX_LOAD_U32(club + 4), highest = REX_LOAD_U32(club + 12), lowest = REX_LOAD_U32(club + 16);
  const uint32_t at_most = REX_LOAD_U32(club + 20), players = REX_LOAD_U32(club + 24);
  const uint32_t limits = REX_LOAD_U32(settings);
  const uint32_t floor = REX_LOAD_U32(limits), cap = REX_LOAD_U32(limits + 4), minimum = REX_LOAD_U32(limits + 8);
  const Day day = Now(ctx, base);
  const uint32_t whose = caller == kClubCheck ? g_team : g_call_up != ~0u ? g_call_up : g_trader;
  const uint32_t ceiling = whose == ~0u ? Ceiling(base, day) : CeilingOf(ctx, base, day, whose);
  const bool over = (payroll > ceiling + kSlack && day.phase != 4) || yearly > ceiling + kAbove || yearly > kHighest;

  uint32_t result = 0, team = g_team;
  const char* what = "club";
  if (caller == kClubCheck) {
    if (g_finish) {
      // Roster Moves may leave an over-the-cap club no dearer than it was, but for the men it needs to dress a team.
      what = "roster moves of club";
      const std::atomic<uint32_t>* before = Before(team);
      const uint32_t was = before ? before->load() : 0;
      if (over && yearly > was) {
        const Bench b = BenchOf(ctx, base, REX_LOAD_U32(g_finish + 52));
        const uint32_t men = (b.skaters <= 18 ? b.hurt_skaters : 0) + (b.goalies <= 2 ? b.hurt_goalies : 0);
        if (yearly - was > men * (minimum + kEmergency)) result = 1;
      }
    } else if (g_asker == kAddOnAdvance) {
      if (over) result = 1;  // no more players for it
    } else if (over && !MayBeOver(ctx, base, day, team)) {
      result = 1;
    }
  } else {
    const uint32_t old = ctx.r22.u32;  // the club's money before the deal
    const uint32_t was = REX_LOAD_U32(old + 4);
    what = "deal of club";
    team = whose;
    if (over) {
      result = 1;
      if (g_call_up != ~0u && yearly > was) {
        // One man up for another sent down before.
        const std::atomic<uint32_t>* before = Before(g_call_up);
        if (before && yearly <= before->load()) return void(ctx.r3.u64 = 0);
        // The emergency exception: too few who can play because of injuries, and a man near the lowest salary.
        if (yearly - was <= minimum + kEmergency) {
          const Bench b = BenchOf(ctx, base, list);
          if ((b.skaters < 18 && b.hurt_skaters) || (b.goalies < 2 && b.hurt_goalies)) return void(ctx.r3.u64 = 0);
        }
      }
    } else if (payroll < floor - kSlack && yearly < was &&
               (REX_LOAD_U8(day.calendar + 96) || day.phase == 2 || day.phase == 3)) {
      result = 2;
    }
    if (!result && lowest < minimum && lowest < REX_LOAD_U32(old + 16) && players && day.phase != 7) result = 4;
  }
  if (!result) {
    if (highest > cap / 5) result = 3;
    else if (at_most > 1) result = 5;
    else if (players > Call(ctx, base, sub_82B80210, {list})) result = 6;
  }
  Report(team, what, payroll, yearly, highest, lowest, players, ceiling, day, result);
  ctx.r3.u64 = result;
}

// sub_82B5F9B0(r3 = manager, r4 = team): the club check.
REX_EXTERN(__imp__sub_82B5F9B0);
void nhl_payroll_club_check(PPCContext& ctx, uint8_t* base) {
  const uint32_t asker = g_asker, team = g_team;
  g_asker = uint32_t(ctx.lr);
  g_team = ctx.r4.u32;
  __imp__sub_82B5F9B0(ctx, base);
  g_asker = asker;
  g_team = team;
}

// sub_82967808(r3 = trade service: +4 the trade with its two teams, +3208 the side that is wrong): the roster limits of
// a trade, 59 = fine. Online sub_82972BD8 leaves out the club check before it (sub_8293F5A8), when a trade is proposed
// and when an advance carries it out, so the cap would hold no trade back: 18 is the answer that check gives.
REX_EXTERN(__imp__sub_82967808);
extern "C" REX_FUNC(sub_82967808) {
  const uint32_t caller = uint32_t(ctx.lr), service = ctx.r3.u32, manager = REX_LOAD_U32(kManager);
  if (nhl_season_k && REX_LOAD_U8(kCapInUse) && manager && caller == 0x82972E18) {
    const uint32_t rules = (Call(ctx, base, sub_82975100, {}) & 0xFF) ? 0 : 1;
    for (uint32_t side = 0; side < 2; ++side) {
      const uint32_t team = uint32_t(int32_t(int8_t(REX_LOAD_U32(service + 4 + 4 * side))));
      if (Call(ctx, base, sub_82B63C38, {manager, service + 4, team, rules, 0}) != 1) continue;
      REXLOG_INFO("[payroll] a trade of teams {} and {} is refused: {} over the cap", int8_t(REX_LOAD_U32(service + 4)),
                  int8_t(REX_LOAD_U32(service + 8)), team);
      REX_STORE_U32(service + 3208, side);
      return void(ctx.r3.u64 = 18);
    }
  }
  __imp__sub_82967808(ctx, base);
}

// sub_82B63C38(r3 = manager, r4 = trade, r5 = team, r6, r7): what the trade does to the team.
REX_EXTERN(__imp__sub_82B63C38);
extern "C" REX_FUNC(sub_82B63C38) {
  const uint32_t outer = g_trader;
  g_trader = ctx.r5.u32;
  __imp__sub_82B63C38(ctx, base);
  g_trader = outer;
}

// sub_829D1BE8(r3 = roster service, r4 = team, r5): Roster Moves closes; 0 = saved, else what is wrong.
REX_EXTERN(__imp__sub_829D1BE8);
extern "C" REX_FUNC(sub_829D1BE8) {
  const uint32_t team = ctx.r4.u32, outer = g_finish, manager = REX_LOAD_U32(kManager);
  g_finish = ctx.r3.u32;
  __imp__sub_829D1BE8(ctx, base);
  g_finish = outer;
  std::atomic<uint32_t>* before = Before(team);
  if (nhl_season_k && before && team < uint32_t(GMC32(30, 32)) && manager && !ctx.r3.u32)
    *before = REX_LOAD_U32(Call(ctx, base, sub_82B5F478, {manager, team}) + 4);
}

// sub_829D39E8(r3, r4 = team): the recount after each move.
REX_EXTERN(__imp__sub_829D39E8);
extern "C" REX_FUNC(sub_829D39E8) {
  g_moving = true;
  __imp__sub_829D39E8(ctx, base);
  g_moving = false;
}

// sub_82B63CF0(r3 = manager, r4 = player, r5 = 0 up from the farm / 1 down, r6 = team): what the move would do.
REX_EXTERN(__imp__sub_82B63CF0);
extern "C" REX_FUNC(sub_82B63CF0) {
  const uint32_t outer = g_call_up;
  g_call_up = ctx.r5.u32 == 0 ? ctx.r6.u32 : ~0u;
  __imp__sub_82B63CF0(ctx, base);
  g_call_up = outer;
}

// sub_82B696A8(r3 = &settings, r4 = a club's money, r5 = &today, r6 = team): the room under the cap.
REX_EXTERN(__imp__sub_82B696A8);
extern "C" REX_FUNC(sub_82B696A8) {
  if (!nhl_season_k || !REX_LOAD_U8(kCapInUse)) return __imp__sub_82B696A8(ctx, base);
  const uint32_t team = ctx.r6.u32, user = REX_LOAD_U32(kCapUser);
  uint32_t payroll = Call(ctx, base, sub_82B5F038, {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32});
  if (user) payroll = Call(ctx, base, sub_82B65790, {user, team, payroll, 1, 0});
  const uint32_t ceiling = CeilingOf(ctx, base, Now(ctx, base), team);
  ctx.r3.u64 = payroll < ceiling ? ceiling - payroll : 0;
}

// sub_82B639C8(r3 = manager, r4 = team) -> the money a day for the players' salaries. The game and the CPU fill a
// roster within it: for a club that may stand over the cap it is what the club pays now, or the best players would go
// to the farm for a roster that costs no more than the cap.
void nhl_payroll_budget(PPCContext& ctx, uint8_t* base, uint32_t manager, uint32_t team) {
  if (!nhl_season_k || !REX_LOAD_U8(kCapInUse)) return;
  const uint32_t yearly = REX_LOAD_U32(Call(ctx, base, sub_82B5F478, {manager, team}) + 4);
  const uint32_t days = std::max(REX_LOAD_U32(kSettings + 24), 1u);
  if (yearly <= REX_LOAD_U32(kSettings + 4) || !MayBeOver(ctx, base, Now(ctx, base), team)) return;
  ctx.r3.s64 = std::max<int32_t>(ctx.r3.s32, int32_t(yearly / days));
}

// sub_82B4F690() -> the floor, sub_82B4F6B0() -> the cap (below): where the game asks whether a club may still offer a
// contract, summer's. sub_82B992F8, on an advance and where the CPU "fixes" the clubs of a new league,
// scales all contracts of a club the check finds something wrong with until they fit between the two: a season's
// contracts are the real ones and stay.
constexpr uint32_t kFitFloor = 0x82B9934C, kFitCap = 0x82B99354;
REX_EXTERN(__imp__sub_82B4F690);
extern "C" REX_FUNC(sub_82B4F690) {
  const uint32_t caller = uint32_t(ctx.lr);
  __imp__sub_82B4F690(ctx, base);
  if (nhl_season_k && caller == kFitFloor) ctx.r3.u64 = 0;
}
REX_EXTERN(__imp__sub_82B4F6B0);
extern "C" REX_FUNC(sub_82B4F6B0) {
  const uint32_t caller = uint32_t(ctx.lr);
  __imp__sub_82B4F6B0(ctx, base);
  if (nhl_season_k && caller == kFitCap) return void(ctx.r3.u64 = 0x7FFFFFFF);
  if (nhl_season_k && REX_LOAD_U8(kCapInUse) && (caller == 0x82964C34 || caller == 0x829D3A5C || caller == 0x829DB500)) ctx.r3.u64 = Ceiling(base, Now(ctx, base));
}
