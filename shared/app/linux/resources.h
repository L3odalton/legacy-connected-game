// The artwork and fonts built into the game (the .rc.in lists on Windows): a table the build
// makes with the files behind it (tools/build/linux/configure.cmake), ended by a null name.
#pragma once

#include <cstdint>

struct NhlResource {
  const char* name;  // "10203" or "CARD_GOLD"
  const uint8_t* begin;
  const uint8_t* end;
};
extern "C" const NhlResource nhl_resources[];
