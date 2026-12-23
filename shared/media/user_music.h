#pragma once

// The console's "My Music" for the game's Custom Audio: the folders under NHL_MUSIC_DIR are its
// playlists. Windows only; without the variable or the folder nothing changes.

namespace nhl::user_music {

void Install();   // before the game starts
void Shutdown();  // stops feeding the game before the kernel goes away

}  // namespace nhl::user_music
