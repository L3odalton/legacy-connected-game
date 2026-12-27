# The launcher

`lc-launcher/` (SDL3, Dear ImGui) installs the game from the player's own disc, connects to a server and starts the game.

- **Version:** the first line of `lc-launcher/app/whats_new.txt`. Write an entry there before each new file; players see it under
  "What's new". `version.txt` in the package holds an id made from the content.
- **Update:** `lcconnect launcher` loads only files that differ. Log `logs/updates.log`.
  The new launcher starts with `--updated` and then loads the server's new parts (below) without another click.
- **Server address:** the server appends it to the file when a player downloads it from the portal (`LCADDR01`, `package.cpp`).
  The built file has none.
- **Scripted run:** `launcher_test.exe --script <file>` plays input from a file and takes pictures (commands in `main.cpp`). Set an
  `APPDATA` of its own, so that the real sign-in stays as it is.

## What comes from the server

Three parts, as the server and the Season Builder have them:

| Part | Name on disk | |
|---|---|---|
| Season | `season` | the 32 teams with all that belongs to them; one season at a time, or Original |
| Goal songs | `goal_horns` | a mod, wins over the season's own songs |
| Scorebug | `scoreboard` | a mod |

`lcconnect parts [-load] -server <address> -dir <folder>` loads what has changed into `xbox/parts/<part>`; `xbox/parts/server.txt`
names the parts that are on. `xbox::parts_on` (`app/xbox.cpp`) is the only place that decides which parts apply.
`xbox::prepare` links them into the game's `_mods` in the order season, goal songs, scorebug, soundtrack. A player can add the
same files as mods.

The server's mod Icon passing has no files, as its code is in the game: `server.txt` names it (`icon_passing`) while it is on, and
`xbox::icon_passing_allowed` reads that before an online game. The player's own switch is Settings > Controller
(`icon_passing` in `xbox/nhl_enhancements.ini`); offline it alone decides.

## Logs

Per start: `logs/game_<time>.launcher.log`, `.lcconnect.log`, `.out.log`, `.err.log`.
