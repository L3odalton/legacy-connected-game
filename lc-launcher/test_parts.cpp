// Test: test_parts <empty folder>
// What is laid over the Xbox 360 build's game for each choice of season and mods, online and offline,
// and what an installation of 1.0.9 becomes. Small made-up files; it works in the folder alone.
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <set>
#include <sstream>

#include "app/pages.h"
#include "ini.h"
#include "xbox.h"

void system_dialog(SDL_Window*, App::Pick, const std::filesystem::path&) {}        // the launcher's, in main.cpp

namespace fs = std::filesystem;
using Files = std::map<std::string, std::string>;       // by its place in _mods

namespace {
int failed = 0;
fs::path dir;

void check(bool ok, const std::string& what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failed += !ok;
}

void write(const fs::path& f, const std::string& text)
{
    fs::create_directories(f.parent_path());
    fs::remove(f);      // it may be linked to
    std::ofstream(f, std::ios::binary) << text;
}

Files laid()
{
    Files out;
    const fs::path mods = xbox::game(dir) / "_mods";
    if (fs::exists(mods))
        for (const auto& e : fs::recursive_directory_iterator(mods))
            if (e.is_regular_file() && e.path().filename() != "lc-files.txt") {
                std::ifstream f(e.path(), std::ios::binary);
                out[e.path().lexically_relative(mods).generic_string()] = std::string(std::istreambuf_iterator<char>(f), {});
            }
    return out;
}

Files play(bool online)
{
    std::ostringstream log;
    const std::string e = xbox::prepare(dir, online, log);
    if (!e.empty()) check(false, "prepare: " + e);
    return laid();
}

const Files kSeason = { { "db/nhlng.db", "32" }, { "db/teams32.txt", "32" }, { "season/season.txt", "year = 2026\ncap = 1\n" }, { "fe/logo.big", "season" } };
const Files kSeasonSongs = { { "goal_horns/1.mp3", "season 1" }, { "goal_horns/2.mp3", "season 2" } };
const Files kSongs = { { "goal_horns/1.mp3", "mod 1" } };
const Files kBug = { { "fe/ion/game/overlays/overlay_0.big", "bug" } };

void part(const std::string& id, const std::string& version, std::initializer_list<Files> files)
{
    fs::remove_all(xbox::parts(dir) / id);
    for (const Files& l : files) for (const auto& [rel, text] : l) write(xbox::parts(dir) / id / rel, text);
    write(xbox::parts(dir) / id / "season.id", version);
}

Files sum(std::initializer_list<Files> list)
{
    Files out;
    for (const Files& l : list) for (const auto& [rel, text] : l) out[rel] = text;
    return out;
}

void server(const std::string& list) { write(xbox::parts(dir) / "server.txt", list); xbox::settle(dir); xbox::keep_titles(dir); }

void fresh(const char* ini = "")
{
    fs::remove_all(dir);
    write(xbox::game(dir) / "default.xex", "game");
    write(dir / "nhl_settings.ini", ini);
}

std::string roster() { return active_roster(dir.wstring()); }
void choose(const std::string& r) { set_active_roster(dir.wstring(), r); }
bool on(const std::string& id) { for (const xbox::Part& p : xbox::part_mods(dir)) if (p.id == id) return p.on; return false; }

const char* kAll = "season\t2026-27\ngoal_horns\tGoal songs\nscoreboard\tScorebug\n";
void all_here()
{
    part("season", "s1", { kSeason, kSeasonSongs });
    part("goal_horns", "g1", { kSongs });
    part("scoreboard", "b1", { kBug });
    server(kAll);
}
}  // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2 || (fs::exists(argv[1]) && !fs::is_empty(argv[1]))) { printf("usage: test_parts <empty folder>\n"); return 2; }
    dir = fs::absolute(argv[1]) / "game";

    fresh();
    check(play(false).empty(), "new installation, offline: the original game");
    all_here();
    check(roster() == kServerRoster && on("goal_horns") && on("scoreboard"), "what arrives first is on");
    check(xbox::season_title(dir) == "2026-27" && xbox::part_mods(dir).at(0).title == "Goal songs" && xbox::part_mods(dir).at(1).title == "Scorebug", "titles");

    for (int season = 0; season < 2; season++) for (int songs = 0; songs < 2; songs++) for (int bug = 0; bug < 2; bug++) {
        choose(season ? kServerRoster : "");
        xbox::set_part(dir, "goal_horns", songs);
        xbox::set_part(dir, "scoreboard", bug);
        Files want;
        if (season) want = sum({ kSeason });
        if (songs) want = sum({ want, kSongs }); else if (season) want = sum({ want, kSeasonSongs });
        if (bug) want = sum({ want, kBug });
        const std::string what = std::string(season ? "2026-27" : "Original") + (songs ? ", goal songs" : "") + (bug ? ", scorebug" : "");
        check(play(false) == want, "offline " + what);
        check(play(true) == sum({ kSeason, kSongs, kBug }), "online after " + what);
        check(play(false) == want, "offline again " + what);
    }

    all_here();
    check(xbox::season_holds(dir) == "Teams, Goal songs, Salary cap", "what is in the season: " + xbox::season_holds(dir));
    part("season", "s1b", { kSeason, { { "fe/ion/artassets/a.big", "a" }, { "season/season.txt", "year = 2026\r\nrule = hybrid_icing\r\n" } } });
    check(xbox::season_holds(dir) == "Teams, Pictures, Hybrid icing", "and in another: " + xbox::season_holds(dir));
    all_here();

    choose("");
    xbox::set_part(dir, "goal_horns", false);
    xbox::set_part(dir, "scoreboard", false);
    play(true);
    server(kAll);
    check(play(false).empty() && roster().empty(), "Original and all off stay after an online game");
    part("goal_horns", "g2", { { { "goal_horns/1.mp3", "newer" } } });
    part("season", "s2", { kSeason, kSeasonSongs, { { "db/nhlng.db", "newer" } } });
    server(kAll);
    check(!on("goal_horns") && roster().empty() && play(false).empty(), "newer versions of what is off stay off");
    xbox::set_part(dir, "goal_horns", true);
    check(play(false) == Files{ { "goal_horns/1.mp3", "newer" } }, "the newer version is played once it is on");

    check(!xbox::icon_passing_allowed(dir), "icon passing only when the server names it");
    server(std::string(kAll) + "icon_passing\tIcon passing\n");
    check(xbox::icon_passing_allowed(dir) && xbox::part_mods(dir).size() == 2 && play(true) == sum({ kSeason, kSongs, kBug, { { "goal_horns/1.mp3", "newer" }, { "db/nhlng.db", "newer" } } }), "named, it is allowed and changes no file");

    server("season\t2026-27\n");
    check(play(true) == sum({ kSeason, kSeasonSongs, { { "db/nhlng.db", "newer" } } }), "online without the mods: the season with its songs");
    check(play(false) == Files{ { "goal_horns/1.mp3", "newer" } }, "a mod that is off at the server stays for offline");
    server("");
    check(play(true).empty() && !fs::exists(xbox::game(dir) / "_mods" / "goal_horns"), "online with nothing on: the original game, no empty folders");
    choose(kServerRoster);
    check(play(false) == sum({ kSeason, { { "db/nhlng.db", "newer" } }, { { "goal_horns/1.mp3", "newer" } } }), "the season stays for offline");
    check(xbox::part_mods(dir).at(1).title == "Scorebug" && xbox::season_title(dir) == "2026-27", "and the titles");
    server("season\ngoal_horns\n");
    check(play(true) == sum({ kSeason, { { "db/nhlng.db", "newer" } }, { { "goal_horns/1.mp3", "newer" } } }), "a list without titles");

    choose("");
    part("season", "s3", { kSeason, { { "season/season.txt", "year = 2027\n" } } });
    server("season\t2027-28\n");
    check(roster() == kServerRoster && xbox::season_title(dir) == "2027-28", "a new season is chosen");
    choose("");
    part("season", "s2", { kSeason });
    server(kAll);
    check(roster().empty(), "one that was here before is not");

    fresh();
    part("scoreboard", "b1", { kBug });
    server("scoreboard\tScorebug\n");
    check(xbox::part_mods(dir).size() == 1 && xbox::season_title(dir).empty() && play(false) == kBug, "a mod without a season");

    // 1.0.9: the songs a part of their own, server.txt without titles
    const auto old = [](const char* ini) {
        fresh(ini);
        part("season", "s0", { kSeason });
        part("goal_horns", "g0", { kSeasonSongs });
        part("scoreboard", "b0", { kBug });
        write(xbox::parts(dir) / "server.txt", "season\ngoal_horns\nscoreboard\n");
        write(xbox::game(dir) / "_mods" / "lc-files.txt", "123\nfe/old.big\n");
        write(xbox::game(dir) / "_mods" / "fe" / "old.big", "old");
    };
    old("[launcher]\nseason_from = x\n");
    xbox::settle(dir);
    check(!fs::exists(xbox::parts(dir) / "goal_horns") && xbox::part_mods(dir).size() == 1, "1.0.9: the songs go into the season");
    check(roster() == kServerRoster && play(false) == sum({ kSeason, kSeasonSongs, kBug }), "1.0.9, nothing chosen: the last state from the server");
    old("[launcher]\nroster =\n");
    check(play(false) == kBug && roster().empty(), "1.0.9, Original chosen: it stays, the scorebug is a mod now");
    part("goal_horns", "g1", { kSongs });
    server(kAll);
    check(on("goal_horns") && fs::exists(xbox::parts(dir) / "goal_horns") && play(true) == sum({ kSeason, kSongs, kBug }), "then the mod Goal songs arrives");
    fresh();
    for (const auto& [rel, text] : sum({ kSeason, kSeasonSongs })) write(dir / "xbox" / "season" / rel, text);
    write(dir / "xbox" / "season" / "season.id", "x");
    check(play(false) == sum({ kSeason, kSeasonSongs }), "1.0.8: the one folder");

    // what players added
    all_here();
    write(xbox::game(dir) / "mods" / "Own" / "db" / "nhlng.db", "own");
    write(xbox::game(dir) / "mods" / "Horn" / "goal_horns" / "5.mp3", "own horn");
    choose("Own");
    const auto enabled = [] {
        std::ifstream f(xbox::game(dir) / "mods" / "enabled.txt");
        std::set<std::string> out;
        for (std::string l; std::getline(f, l);) if (l[0] != '#') out.insert(l);
        return out;
    };
    check(play(false) == sum({ kSongs, kBug, { { "goal_horns/5.mp3", "own horn" } } }) && enabled() == std::set<std::string>{ "Own", "Horn" }, "an own roster instead of the season, own and the server's mods");
    check(play(true) == sum({ kSeason, kSongs, kBug }) && enabled().empty(), "online without them");
    choose(kServerRoster);
    set_mod_enabled(dir.wstring(), "Horn", false);
    check(play(false) == sum({ kSeason, kSongs, kBug }) && enabled().empty(), "the season, the own mod off");

    fs::remove_all(dir);
    printf("%d failed\n", failed);
    return failed != 0;
}
