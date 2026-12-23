#pragma once

// The console's "My Music" for the game's Custom Audio: the folders under NHL_MUSIC_DIR are its
// playlists. Windows only; without the variable, its folder and a goal horn folder nothing changes.
//
// The season's goal horns (<horn_dir>/<team 0..31>.mp3) are playlists of one song each which no
// enumeration lists; goal_horn.cpp names them to the game.

#include <filesystem>

namespace nhl::user_music {

void Install(const std::filesystem::path& horn_dir);  // before the game starts
void Shutdown();  // stops feeding the game before the kernel goes away

bool HasGoalHorn(int team);  // looks at the file now: a season may be laid at any time

}  // namespace nhl::user_music
