// The Xbox 360 build of the game: <dir>\xbox\nhllegacy.exe (a program file, it comes with the
// launcher) and the player's game in <dir>\xbox\game, saves and caches in <dir>\xbox\user. An
// installation holds this build's game or the PS3 build's; the disc the player brings decides.
//
// xbox\game is the disc's files, copied from the player's image by the helper (lcconnect xbox
// -iso), plus _compiled: the disc's archives unpacked, which the game exe does itself
// (--lc_unpack). What the server hands out comes in this build's own form and in parts (lcconnect
// parts) to xbox\parts, a folder each with its version in season.id: season (the 32 teams with
// their graphics, schedule and goal songs, in short all of a season), and the mods beside it, goal_horns
// and scoreboard. server.txt there names those that are on at the server, a line each: name, tab, title.
#pragma once
#include <atomic>
#include <filesystem>
#include <map>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace xbox {
namespace fs = std::filesystem;

constexpr uint64_t kNeeds = 21;                 // GB: the disc's files and the unpacked archives
inline fs::path exe(const fs::path& dir) { return dir / "xbox" / "nhllegacy.exe"; }
inline fs::path game(const fs::path& dir) { return dir / "xbox" / "game"; }
inline fs::path user(const fs::path& dir) { return dir / "xbox" / "user"; }
inline fs::path parts(const fs::path& dir) { return dir / "xbox" / "parts"; }     // the server's, as the helper loaded them

bool disc(const fs::path& image);               // an Xbox 360 disc image, by its file system's mark
bool installed(const fs::path& dir);            // this build's game is there, whole

// Copies the game from the image and unpacks it; anew (a repair): files that are there are
// written again. Blocking; frac gets 0..1, cancel stops it (error "cancelled"). "" or what the
// player reads; the helpers' lines go to log.
std::string install(const fs::path& dir, const fs::path& image, bool anew, std::atomic<double>& frac, const std::atomic<bool>& cancel, std::string& log);

// The build's own settings file, xbox\nhl_enhancements.ini (key=value). The pages Graphics and
// Sound read and write it; set keeps what else is in it, and saves nothing when the file cannot be read.
std::map<std::string, std::string> settings(const fs::path& dir);
void set(const fs::path& dir, const std::vector<std::pair<std::string, std::string>>& values);
// The volume of the player's own songs in dB: that file's, else the one the page Music kept in nhl_settings.ini.
std::string music_gain(const fs::path& dir);
// Before a game: no presence in other programs, and in a new file fullscreen and no counters on the picture.
void prepare_settings(const fs::path& dir);

// Online the server decides alone, what it has on is played. Offline the player's choice counts, which
// no online game changes: a season ([launcher] roster in nhl_settings.ini: kServerRoster, a mod with a
// roster, or "" for the original game) and each of the server's mods on or off ([parts]). What the
// server sent stays here for that, also when it is off there later.
struct Part { std::string id, title; bool on; };
std::string season_title(const fs::path& dir);          // of the server's season that is here, else ""
std::string season_holds(const fs::path& dir);          // what is in it: "Teams, Pictures, ...", as on the server's page Game
std::vector<Part> part_mods(const fs::path& dir);       // the server's mods that are here
void set_part(const fs::path& dir, const std::string& id, bool on);
std::map<std::string, std::string> server_titles(const fs::path& dir);     // of what is on at the server
void keep_titles(const fs::path& dir);                  // when all of that is here: offline has other sources
// Moves over what an earlier launcher left, and chooses a season that was never here before. Before
// anything looks at the parts.
void settle(const fs::path& dir);

// Online the server allows icon passing or not; whether the player uses it is his own setting.
bool icon_passing_allowed(const fs::path& dir);

// The server's parts that are played, in the order they are laid over the game.
std::vector<std::string> parts_on(const fs::path& dir, bool online);
// What is played is laid over the game, in xbox\game\_mods: the server's parts, then the
// soundtrack with the player's songs (xbox\trax). And the game's list of mods that are on is
// written: offline the ones chosen on the page Mods.
// Blocking. "" or an error for the log.
std::string prepare(const fs::path& dir, bool online, std::ostream& log);
}  // namespace xbox
