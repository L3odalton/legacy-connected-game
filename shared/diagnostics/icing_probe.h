#pragma once

#include <cstdint>

#include "shared/gameplay/hybrid_icing.h"

// Dev probe of the icing rules (NHL_ICING_LOG=1): see icing_probe.cpp.
namespace nhl::icing_probe {
bool Pose(uint8_t* base, uint32_t was[7]);           // the goalie staged for the step, and put back
void Back(uint8_t* base, const uint32_t was[7]);
void Step(uint8_t* base, icing::Goalie goalie);      // before the rules' icing step
void Stepped(uint8_t* base, uint8_t before);         // after it, with the phase before
uint32_t Place(uint8_t* base);                       // before the release is judged; the puck's own place
void Release(uint8_t* base, uint32_t place);         // after it
}  // namespace nhl::icing_probe
