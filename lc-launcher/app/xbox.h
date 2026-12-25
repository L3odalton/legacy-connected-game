// The Xbox 360 build of the game: <dir>\xbox\nhllegacy.exe (a program file, it comes with the
// launcher) and the player's game in <dir>\xbox\game, saves and caches in <dir>\xbox\user. An
// installation holds this build's game or the PS3 build's; the disc the player brings decides.
//
// xbox\game is the disc's files, copied from the player's image by the helper (lcconnect xbox
// -iso), plus _compiled: the disc's archives unpacked, which the game exe does itself
// (--lc_unpack). The season the server plays comes in this build's own form (lcconnect season
// -build xbox) to xbox\season.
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
inline fs::path season(const fs::path& dir) { return dir / "xbox" / "season"; }   // the server's, as the helper loaded it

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

// What is played is laid over the game, in xbox\game\_mods: online the server's season
// (xbox\season, which the helper loads in this build's own form), offline the season only with
// the server's roster; both times the soundtrack with the player's songs (xbox\trax). And the
// game's list of mods that are on is written: offline the ones chosen on the page Rosters & mods.
// Blocking. "" or an error for the log.
std::string prepare(const fs::path& dir, bool online, std::ostream& log);
}  // namespace xbox
