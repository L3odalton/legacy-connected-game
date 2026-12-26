// The season a league plays in (documentation/game/season-year.md). The game counts its seasons from 2015: calendar
// rows, birth years, drafts and contracts are on that count, and stay on it. A season file (`_mods/season/season.txt`)
// or a GM Connected league's state 110 names the real first autumn. `nhl_season_k` is the difference: the dates the
// game makes and the years it shows are that much later.
#pragma once

#include <cstdint>
#include <filesystem>

// Years between the league's first autumn and 2015: 0 with the game's own season.
extern "C" int32_t nhl_season_k;

// A year on its way into a date (sub_82E27EC0): one on the game's count moves to the season's.
extern "C" uint32_t nhl_season_date_year(uint8_t* base, uint32_t year);

// A year the game shows from its data: only its own seasons (2015 on) move, a real earlier season stays.
inline uint32_t nhl_season_shown(uint32_t year) { return int32_t(year) >= 2015 ? year + nhl_season_k : year; }

// The year of a player's draft as shown. One drafted in the game has the game's count, like his birth year; the season
// file's roster has the real year beside a birth year on the game's count, so its draft ages are k too high.
inline uint32_t nhl_season_draft_year(uint32_t year, uint32_t birth) {
  return year != 2155 && birth && int32_t(year) - int32_t(birth) < 18 + nhl_season_k ? nhl_season_shown(year) : year;
}

struct PPCContext;
// The front end opened a mode: a league made now plays the season in use, with its salary cap.
void nhl_season_reset(PPCContext& ctx, uint8_t* base);

// The rules a season file brings (`rule = <name>`, one a line). A rule's code is in the game; without its name, and with
// the game's own season, the game plays its own. Online everybody has the server's season, so the simulation may ask.
struct nhl_season_rules {
  bool hybrid_icing = false;  // shared/gameplay/hybrid_icing.h
};
const nhl_season_rules& nhl_season_rule();

// The season in use, read when the game's files are mounted. No file: the game's own season.
void nhl_season_load(const std::filesystem::path& file);

// A saved or GM Connected league is loaded (sub_82B1B9D8, r3 = a League): its own season from here on.
// Only a GM Connected league has a state 110: offline that number belongs to something else.
void nhl_season_league(PPCContext& ctx, uint8_t* base, uint32_t league, bool gm_connected);

// Days from 1900-01-01 (the game's day numbers: 2015-09-11 is 42256) to a date; month and day from 0.
int32_t nhl_season_day_number(int32_t year, int32_t month0, int32_t day0);
