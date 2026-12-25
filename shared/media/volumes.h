#pragma once

#include <string>

// The volumes of nhl_enhancements.ini: the seven of the game's own Volume Settings screen, and
// three the game has none for. The file is the one place they are kept, one set for every profile on
// the PC: its values are written into the settings of whichever profile is loaded, and a change in
// the game's own screen or the F1 menu is saved to the file. It is read once, at the first use: the
// launcher, which is out of the way while the game runs, sets what counts from the next start. A key
// that is not in the file leaves the game's setting as it is.

namespace nhl::volumes {

enum Volume {
  kCommentary,
  kMenuMusic,
  kArenaMusic,
  kSfx,
  kCrowd,
  kAnnouncer,
  kGoalHorn,
  kPeriodHorn,   // on top of the SFX: 10 is the level the game has it at
  kGoalSongs,    // the season's (goal_horn.cpp); on top of the arena music
  kCustomMusic,  // the player's own playlists; on top of the menu or arena music
  kCount
};
inline constexpr int kMax = 10;

const char* Name(Volume v);  // as the game writes it
int Get(Volume v);           // 0..kMax: the file's, else what counts without it
void Set(Volume v, int level, bool save);  // live: the game takes it over at its next frontend update
bool SetByKey(const std::string& key, int level);  // the scripted pad's: live and saved; false: no such key

// Linear gain of the PCM handed to the game (user_music.cpp).
float GoalSongGain();
float CustomMusicGain();

}  // namespace nhl::volumes
