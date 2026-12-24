// Host decoding of the game's VP6 movies (see vp6_bridge.cpp). Called from the movie decoder
// hooks in shared/media/vp6_hooks.cpp.
#pragma once

#include <cstdint>
#include <string_view>

namespace nhl::vp6 {

// A movie has one decoder for its colour pictures and, when it has a mask, a second one: an
// ordinary VP6 stream of the same size whose luma is the alpha.
enum class Stream { kColor, kAlpha };

// Where one picture goes in guest memory (host pointers, pitches in bytes). Rows are bottom-up,
// the order the codec stores them in, unless top_down. An alpha picture only has `y`.
struct Planes {
  uint8_t *y = nullptr, *u = nullptr, *v = nullptr;
  uint32_t y_pitch = 0, u_pitch = 0, v_pitch = 0;
  bool top_down = false;
  const char* layout = "";  // for the log
};

struct Size {
  uint32_t width = 0, height = 0;
};

// The game set up a decoder (its guest address names it) for pictures of this size.
void Open(uint32_t decoder, Stream stream, Size size);
// Decodes one compressed picture. Returns the size of the picture Publish will write.
Size Decode(uint32_t decoder, Stream stream, uint32_t movie, const uint8_t* chunk, uint32_t bytes, uint32_t index);
// Writes the decoder's current picture: the one just decoded, else the last good one, else black
// (alpha: transparent).
void Publish(uint32_t decoder, const Planes& to);
// The game tears the decoder down.
void Close(uint32_t decoder);

}  // namespace nhl::vp6

// True only while the player is publishing a RinkSide replay wipe.
bool BroadcastWipeActive();
void BroadcastRecap(std::string_view lines);
