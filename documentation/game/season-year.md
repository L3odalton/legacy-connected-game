# The season's year

The game counts seasons from 2015: calendar rows, birth years, contract ends, draft years and picks are kept on that
count. A season file `_mods/season/season.txt` (`year = 2026`) or a GM Connected league's state 110 names the real first
autumn. The data stays as it is; `nhl_season_k` (real first autumn - 2015) moves every date the game makes and
every year it shows (`online/client/gm-connected/season_year.cpp`, sites: stage `season` of
`tools/codegen/gmc32_sites.py`). Without a season file k is 0 and nothing changes.

## The rules of a season

The season file names the rules it brings, one a line: `rule = hybrid_icing`. The code of each is in the game
(`nhl_season_rule()`); one that is not named does not play. They belong to the file in use, not to the league: online
everybody has the server's season, which the launcher lays over the game before every start. Two players must not have
different ones in a match, as the simulation asks for them: after a season with other rules is put on the server, a game
that was already running has the old ones until it is started again. The salary cap is not a `rule`: it is there with the `cap` lines.

## Where k comes from

| Moment | k |
| --- | --- |
| start | the season file's year |
| a career or GM Connected opens (`nhl_gmc32_series`) | the season file's year again: a league made now plays that season |
| a GM Connected league is loaded (`sub_82B1B9D8`) | its state 110, which the server writes; the server's data is the same for every client |
| a league without 110, or an offline save | the autumn its date's season began in - its season on the game's count (state 13), whatever season file is installed |
| Play Now, a match online | unchanged: what the last league left, or the season file's year |

**The autumn of a date** (`AutumnOf`, `online/client/gm-connected/season_count.h`). The game raises its count when tomorrow
reaches the day at +20 of the league calendar (`sub_82BAB840`). `sub_82B3D030` makes that day October 2 (month 9, day 1,
both from 0), or earlier: 4 days before the first game without a preseason, September 13 with one (state 41). A new league
begins in September with its season already counted. So from October 2 on a date belongs to its own year's season, until
June to the last year's, and between them the phase (state 2) tells: 1 and 2 are the new season's, 5 to 9 the old one's.
A career that begins with the draft has the count 2014 and phase 5.

**The salary cap of a new league** comes from defaults (`0x83A15268` floor and cap, `0x83BDC294` lowest, `0x83BDC290` rookie),
which `sub_82B0BEC8` stores in its states 15 to 19 and Select Team shows. The game reads them from the table
(`sub_82B5FAD8`) at the start and when a league is closed, then still with the closed league's year; `nhl_season_reset`
reads them again when a mode opens. A loaded league takes its figures from its states (`sub_82B57ED0`).

**In a match** two copies can have a different k: Play Now and a match online do not reset it. The same seeded Play Now match
with k = 0, 1 and 11 had the same digests on every tick (`tools/e2e/determinism_check.ps1`, `tools/analysis/digest_compare.py`).
By direct calls the simulation pass reaches no payroll hook and only one thing made from k: a player's age (`sub_829803E8`;
`sub_82B0E070` rates by it). Birth year and date move by the same k, and without a league the date is 2015-09-15, so the age
is the same for every k. Not measured: a match with online pros.

The log names the season at each load (`[season] the league began in 2026-27 ...`) and the cap when a mode opens
(`[season] a mode opens: ...`). A season file made for this needs births, contract ends and calendar on the game's count and
the weekdays of the real season, as the season builder writes them. A year without a `cap` line has the last one's before it.

## Dates

`sub_82E27EC0` (year, month, day -> day number, days since 1900) gets years of both kinds. The rule
(`DateYear`): a year before 2010 is a birthday; 2015 and a year more than one behind the league's own date are on the
game's count and move by k; any other is a real one already. It holds for later seasons too, when the game's count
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
| `sub_82BBCAE8`, `sub_82BBCBB8` | `func_004A8C00`, `func_004A8D70` | salary cap table (floor, cap; lowest, rookie) | the season file's `cap` lines by year |
| `sub_829CF1D0`, `sub_82B1E368`, `sub_82B1E988`, `sub_82B3BDC8`, `sub_82B445D0`, `sub_82BAD200` | not changed there | a date's year held against the data's (season statistics, a day's events, schedules, a new league's first season) | the date's year - k |
| `sub_82B5F0E0` and others | not changed there | what is wrong with a club's payroll | see below |
| `sub_82970DE0`, `sub_829CB6C8`, `sub_82AA6CD0`, `sub_82B906F8` | not changed there | a draft pick in texts, trade lists, trade offers and phone calls | shown year |
| `sub_82976468`, `sub_829E3328` | not changed there | a player's draft | see below |

A shown year is k later from 2015 on; an earlier one is a real season and stays. A player's draft: the roster has the
real year (2022) beside a birth year on the game's count, a player drafted in the game has both on the game's count.
The draft age tells them apart (`nhl_season_draft_year`), so nothing stored changes and the server gets what it always got.

## Payroll against the real limits

`online/client/gm-connected/payroll.cpp`, only while `nhl_season_k` is set and the league plays with a cap. The figures are
the season file's `cap` lines (2026-27: floor 76.9M, cap 104.0M, lowest 850,000), online the league's states 18, 19 and
15. The record is `0x83A15328`: floor, cap, lowest, rookie, +16 the season's first day, +20 its last, +24 its days.

| Rule | Where |
| --- | --- |
| A contract below the season's lowest salary counts as the lowest | online the server's records; at a season change the game (`sub_82B6DF90`) |
| A one-way contract on the farm counts above the lowest + 375,000 | the game itself (`sub_82B4F7E0`: 1,225,000 in 2026-27) |
| Summer (phases 8 and 1, and 2 before the first day): a tenth more than the cap for a club with a general manager, the cap for the computer's | `CeilingOf` |
| The floor and the lowest salary keep no club from playing | `sub_82B5F0E0` |
| Over the cap: play, but no dearer | below |

**Phases** (`sub_82AF9928`): 1 a new league before its season, 2 the regular season, 3 after the deadline, 4 playoffs, 5
after them, 6 from June 24, 7 contracts are renewed (June 26 to 30), 8 free agency (from July 1), 9 the league is complete. The
first day (`sub_82B4F3E8`) is the first game's offline; online the start of the first schedule period, later October 1.

**The check** (`sub_82B5F0E0`: 0 fine, 1 over the cap, 2 under the floor, 3 a salary above a fifth of the cap, 4 one below
the lowest, 5 two at a fifth, 6 too many players) is asked about a club as it is (`sub_82B5F9B0`) and about a deal
(`sub_82B62F70`, which lets a 1 pass when the yearly salaries do not rise). A club that fails it cannot play, and the game
redoes its roster (`sub_82B9AAC0`), already when its general manager opens a roster screen (`sub_831A3360`).

- In a league's first season a club over the cap passes: the rosters are the real clubs' with the players they have on
  long-term injured reserve. From the second season on the cap counts from the first day for a general manager, as in the
  game itself; a club of the computer's still plays.
- Trades, signings and call-ups that raise its payroll are refused, the others go through. `g_before` is what the club paid
  before its general manager began to move players, so a man sent down makes room for one who earns no more, and Roster
  Moves refuses to close (`sub_829D1BE8`, message 38) with a dearer roster.
- Online the game leaves the cap out of every trade (`sub_82972BD8` skips `sub_8293F5A8`). The hook on `sub_82967808` asks
  for it there, when a trade is proposed and again when an advance carries it out.
- Emergency: with fewer than 18 healthy skaters or 2 healthy goalies because of injuries, a man at up to the lowest salary +
  100,000 may still come up. The CPU fills a roster on an advance (`sub_83172068`).
- The money the game fills a roster with (`sub_82B639C8`) is what such a club pays now. With the plain cap the Rangers
  (118.1M) had 19 of their best players sent to the farm when Roster Moves opened.
- `sub_82B992F8` scales all contracts of a club that fails the check until they fit between floor and cap, on an advance and
  where the CPU "fixes" the clubs of a new league. It does not here.
- After a season change the cap and the floor are the season file's; the game lifts them to its dearest clubs.

**Offline** (Season, Be a GM) the same functions decide. Only the contracts below the lowest salary keep their salary until
the first season change; the check does not mind them.

**Not the real rule**: the game cannot tell who started over the cap, so in a league's first weeks a club may use the tenth
and keep it that season. The next season's figures count from the end of the playoffs (phase 5, about June 21).

The log has a line per club whenever its figures change: `[payroll] club 19: 23 players, payroll 111930000, ... -> 0`.

## Checks

`tools/tests/test_season_count.ps1` has the arithmetic: the season of a date, the years of dates, the cap line of a year.
`tools/e2e` has no rig for this. Seen in the game on 2026-12-25 with the 2026-27 season: Season, Be a GM and Be a Pro start on
the right weekday with the season's schedule rows, contract columns 26-27 on, ages, the $104.0M cap, picks 2027 on; a new
32-team GM Connected league advanced five periods with the scheduled number of games; a career saved without a season
file still opens on 2015-16. A Be a GM career simulated through the draft (`2027 Rookie Draft`) and the summer into
2027-28: cap $113.5M, picks 2028 on, a player drafted there shows draft year 2027. A 2026-27 career saved on January 15,
2027 opens on that day in 2026-27 without a season file and with one of 2027, one that began with the June 2026 draft
without a file. With the 2026 file a new career after a closed 2015-16 one has the $104.0M cap (the default was still 71.4M),
with the 2027 file one after a closed 2026-27 one has 113.5M (was 104.0M).
