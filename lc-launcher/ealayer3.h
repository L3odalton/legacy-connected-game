// MP3 -> EALayer3, the sound format of the game's own soundtrack: the frames of the MP3 stay as they
// are, only the headers and the order of the bits around them change, so nothing is lost.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

// A whole sound file (SPS): a header block, a data block for each MP3 frame and an end block. The MP3
// must be MPEG-1 Layer 3 (32 to 48 kHz). "" or an error.
std::string ealayer3_from_mp3(const std::vector<uint8_t>& mp3, std::vector<uint8_t>& sps);
