#pragma once

// Text at the render resolution (shared/frontend/hires_text.cpp).
namespace nhl::hires_text {

// How many times finer than 720p glyphs are drawn: 1 leaves the game's own text alone. Called
// once, before the game starts. NHL_TEXT_SCALE (1..4) overrides it.
void SetScale(int scale);

}  // namespace nhl::hires_text
