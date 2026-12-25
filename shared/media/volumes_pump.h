#pragma once

// volumes.h for the frontend update's hook (shared/diagnostics/menu_probe.cpp): lets the game take
// over a changed volume, on the thread its own settings screen works on.

#include "generated/default/nhllegacy_init.h"

namespace nhl::volumes {
void Pump(PPCContext& ctx, uint8_t* base);
}
