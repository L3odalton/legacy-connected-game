# The season's year

The game counts seasons from 2015: calendar rows, birth years, contract ends, draft years and picks are kept on that
count. A season file `_mods/season/season.txt` (`year = 2026`) or a GM Connected league's state 110 names the real first
autumn. The data stays as it is; `nhl_season_k` (real first autumn - 2015) moves every date the game makes and
every year it shows (`online/client/gm-connected/season_year.cpp`, sites: stage `season` of
`tools/codegen/gmc32_sites.py`). Without a season file k is 0 and nothing changes.

## Where k comes from

| Moment | k |
| --- | --- |
| start | the season file's year |
| a mode opens (`nhl_gmc32_series`) | the season file's year again: a league made now plays that season |
| a GM Connected league is loaded (`sub_82B1B9D8`) | its state 110, which the server writes; the server's data is the same for every client |
| a league without 110, or an offline save | from its date (state 0) and its season on the game's count (state 13): the same year or one apart = 0, so a career from before the season file keeps 2015-16; otherwise the difference |

The log names the season at each load (`[season] the league plays 2026-27 ...`). A season file made for this needs births,
contract ends and calendar on the game's count and the weekdays of the real season, as the season builder writes them.

## Dates

`sub_82E27EC0` (year, month, day -> day number, days since 1900) gets years of both kinds. The rule
(`nhl_season_date_year`): a year before 2010 is a birthday; a year more than one behind the league's own date is on the
game's count and moves by k; any other is a real one already. It holds for later seasons too, when the game's count
itself reaches 2026. The league's first day (`bagm32.cpp`, `gmc_fixes.cpp`) moves by k through the same number.

## Places changed

The PS3 port's functions are the ones it changes for the same purpose, matched by their surroundings.

| Xbox | PS3 port | What it does | Change |
| --- | --- | --- | --- |
| `sub_82E27EC0` | `func_007336E8` | date to day number | year by the rule above |
| `sub_82974C90` | `func_00163294` | age | birth year + k |
| `sub_829D02D8` | `func_00373478` | age with its fraction | years between - k |
| `sub_82A7A8B0` | `func_002E3FD0` | GetSeasonYear | + k |
| `sub_82AD62F0` | `func_0040E388` | GetCurrentSeasonYearRangeForLeague | + k |
| `sub_82AB5200` | `func_004044A0` | GetSalaryCapYearStrings (contract columns) | + k |
| `sub_82AAD470` | `func_00409100` | GetTeamMatchIDByDate: a date's year against the season's | season + k |
| `sub_82A9DF78`, `sub_82A75080` | `func_002C2940`, `func_002C2214` | award winners' seasons | shown year |
| `sub_829DC830` | `func_00370E84` | player statistics by season | shown year |
| `sub_82B1B9D8` | `func_00272BD4` | a league is loaded | sets k |
| `sub_82BBCAE8` | `func_004A8C00` | salary cap table (floor, cap, lowest, rookie) | the season file's `cap` lines by year |
| `sub_829CF1D0`, `sub_82B1E368`, `sub_82B1E988`, `sub_82B3BDC8`, `sub_82B445D0`, `sub_82BAD200` | not changed there | a date's year held against the data's (season statistics, a day's events, schedules, a new league's first season) | the date's year - k |
| `sub_82B5F0E0` | the same rule, not changed there | what is wrong with a club's payroll | see below |
| `sub_82970DE0`, `sub_829CB6C8`, `sub_82AA6CD0`, `sub_82B906F8` | not changed there | a draft pick in texts, trade lists, trade offers and phone calls | shown year |
| `sub_82976468`, `sub_829E3328` | not changed there | a player's draft | see below |

A shown year is k later from 2015 on; an earlier one is a real season and stays. A player's draft: the roster has the
real year (2022) beside a birth year on the game's count, a player drafted in the game has both on the game's count.
The draft age tells them apart (`nhl_season_draft_year`), so nothing stored changes and the server gets what it always got.

## Payroll against the real limits

A club whose check (`sub_82B5F9B0`) finds a problem cannot play a GM Connected game ("Your team has problems with its
roster"), and each advance lets the CPU redo its roster and lines. With the season file of 2026-27
(sums of its contracts, not seen in the game) no club is under the $76.9M floor, 7 are over the $104.0M cap and 15 have a
contract under the $850,000 minimum. The 28 of 32 clubs that failed in the test league of 2026-12-25 came from an older
roster template (2026-12-11). In a season with a season file the club check leaves out the minimum and the
floor; the cap still counts. Signing a player still asks for the season's minimum, and the CPU's planning
(`sub_82B62F70`) still sees the floor. The check starts when a league is loaded, not in the session that made it.

## Checks

`tools/e2e` has no rig for this. Seen in the game on 2026-12-25 with the 2026-27 season: Season, Be a GM and Be a Pro start on
the right weekday with the season's schedule rows, contract columns 26-27 on, ages, the $104.0M cap, picks 2027 on; a new
32-team GM Connected league advanced five periods with the scheduled number of games; a career saved without a season
file still opens on 2015-16. A Be a GM career simulated through the draft (`2027 Rookie Draft`) and the summer into
2027-28: cap $113.5M, picks 2028 on, a player drafted there shows draft year 2027.
