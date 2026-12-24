#pragma once

#include <string>

#include "shared/media/broadcast_wipe.h"

namespace rinkside::wipe {
// Draws one or two lines into `out.alpha` (out.width x out.height, zeroed). False without the font.
bool DrawCaption(Caption& out, const std::wstring& title, const std::wstring& detail);
}  // namespace rinkside::wipe
