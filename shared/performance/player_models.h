// Which player models the game draws, and whether its ambient occlusion and self-shadow
// passes run. The game picks all three by scene: simple models without both passes in play,
// close-up models with both in replays, goal scenes and cut-ins.
// Drawing only, live. See documentation/renderer.md 3.2.1.
#pragma once

namespace nhl::player_models {

// What a scene gets: the game's own choice, or the play / close-up variant everywhere.
enum : int { kOriginal = 0, kSimple = 1, kDetailed = 2 };  // Item::kModels
enum : int { kPassOriginal = 0, kPassOff = 1, kPassOn = 2 };  // the two passes

enum Item : int { kModels = 0, kAmbientOcclusion = 1, kSelfShadows = 2, kItemCount = 3 };

int Get(Item item);              // reads nhl_enhancements.ini once
void Set(Item item, int value);  // live; does not save

}  // namespace nhl::player_models
