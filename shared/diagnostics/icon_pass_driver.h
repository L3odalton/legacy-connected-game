#pragma once
// NHL_ICON_PASSING_TEST=1 (dev build): plays for the local pad so that icon passes happen unattended
// (tools/e2e/icon_passing_test.ps1).
#include <cstdint>

struct PPCContext;
namespace nhl::icon_passing { struct Deal; }

namespace nhl::icon_pass_driver {
bool On();
// NHL_ICON_PASSING_TEST=4: a teammate is changed for one from the bench while the icons are up; 5: his team gets a
// minor, which ends while they are up. Then the pass goes to the one who came on. Start of an A tick.
void BeforeATick(PPCContext& ctx, uint8_t* base);
// The buttons before and after a tick with the icons up.
void Dealt(uint8_t* base, const icon_passing::Deal& before, const icon_passing::Deal& now);
// Simulation thread, each input tick: where the pad's skater and the puck are.
// NHL_ICON_PASSING_FEED=goalie|skater lays loose pucks ready for his goalie or for him.
void Look(uint8_t* base, uint32_t position, bool has_puck, bool paused);
// What the player sent and the game saw in this tick.
void Seen(uint16_t sent, uint16_t seen, int phase);
// Icons on this picture. In a pause there must be none.
void Drawn(int icons);
// The game began to kick the puck away for a chosen teammate.
void Kicked(uint8_t* base, uint32_t passer, uint32_t mate);
// The captured 12-byte pad: what the driver does with it.
void Play(uint8_t* base, uint32_t pad);
// A pad of the record, before anything reads it. NHL_ICON_PASSING_RECORD=<file> writes them down;
// NHL_ICON_PASSING_REPLAY=<file> puts them in place of this copy's own, as another player's copy gets them.
void Tape(uint8_t* base, uint32_t tick, uint32_t position, uint32_t pad);
}  // namespace nhl::icon_pass_driver
