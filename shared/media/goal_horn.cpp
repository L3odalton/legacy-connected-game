// The season's goal horns. A team's file (user_music.h) plays as if the player had chosen it under
// Custom Audio for the home goal horn, unless they chose something there; the home goal song is
// then left out, as the horn file has the song in it.
//
// Game side: sub_82DA2C58 makes the match's music from the profile's Custom Audio table. For each
// use it asks for the entry, its kind and its order (sub_82A0D6D0 / D7A0 / D878) and, for a
// playlist of the player's, looks the name up (sub_835FAC90). The accessors are told apart by
// their return address; r22 (home team), r18 (kind "player's music") and r25 (the home goal song's
// entry) are the caller's.

#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/media/user_music.h"

namespace {

// An entry: a UTF-16BE name of 40 units, u16 kind (1 the player's, 9 "No Music"), u16 order.
constexpr uint32_t kEntrySize = 84;
constexpr uint32_t kEntryKind = 80;
// The home goal song is use 3, the home goal horn use 14.  // assumed: the meaning of the uses
constexpr uint32_t kSongToHorn = 11 * kEntrySize;
// What the lookup returns: u32 index, then the 820-byte playlist record with its name at +572.
constexpr uint32_t kLookupSize = 824;
constexpr uint32_t kLookupName = 4 + 572;
constexpr int kTeams = 32;

constexpr uint32_t kHornEntryReturn = 0x82DA30B4;
constexpr uint32_t kHornKindReturn = 0x82DA30C8;
constexpr uint32_t kHornOrderReturn = 0x82DA30DC;
constexpr uint32_t kSongKindReturn = 0x82DA2F20;

// assumed: the player's music is kind 1 (XMP backend state 2) also without playlists of their own.
// In any other state nothing here changes the game.
constexpr int kKindPlayers = 1;
constexpr uint32_t kKindNoMusic = 9;

thread_local bool t_injected = false;  // the horn entry just handed out is ours

uint8_t* Guest(uint32_t address) { return REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t*>(address); }

void Put16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}

// assumed: an empty name with kind 0 means the player chose nothing; an explicit "game default"
// looks the same and gets the season's horn too.
bool Unset(uint32_t entry) {
  const uint8_t* p = Guest(entry);
  return !p[0] && !p[1] && !p[kEntryKind] && !p[kEntryKind + 1];
}

// "\x01goal<team>": a name no folder can have.
void PutName(uint8_t* p, int team) {
  for (char c : {'\x01', 'g', 'o', 'a', 'l'}) {
    Put16(p, static_cast<uint8_t>(c));
    p += 2;
  }
  if (team >= 10) {
    Put16(p, static_cast<uint16_t>('0' + team / 10));
    p += 2;
  }
  Put16(p, static_cast<uint16_t>('0' + team % 10));
}

}  // namespace

// The entry of a use.
REX_EXTERN(__imp__sub_82A0D6D0);
extern "C" REX_FUNC(sub_82A0D6D0) {
  const bool horn = static_cast<uint32_t>(ctx.lr) == kHornEntryReturn;
  __imp__sub_82A0D6D0(ctx, base);
  if (!horn) return;
  t_injected = false;
  // assumed: r22 is the home team, numbered as the season's files are.
  const int team = ctx.r22.s32;
  if (ctx.r18.s32 != kKindPlayers || !nhl::user_music::HasGoalHorn(team) || !Unset(ctx.r3.u32))
    return;
  static uint32_t entries[kTeams] = {};
  if (!entries[team]) entries[team] = REX_KERNEL_MEMORY()->SystemHeapAlloc(kEntrySize);
  if (!entries[team]) return;
  uint8_t* e = Guest(entries[team]);
  std::memset(e, 0, kEntrySize);
  PutName(e, team);
  Put16(e + kEntryKind, kKindPlayers);
  ctx.r3.u64 = entries[team];
  t_injected = true;
  REXLOG_INFO("[music] goal horn of team {}", team);
}

// Its kind.
REX_EXTERN(__imp__sub_82A0D7A0);
extern "C" REX_FUNC(sub_82A0D7A0) {
  const uint32_t from = static_cast<uint32_t>(ctx.lr);
  __imp__sub_82A0D7A0(ctx, base);
  if (from == kHornKindReturn && t_injected) ctx.r3.u64 = kKindPlayers;
  // No goal song of the game's after the season's horn.
  if (from == kSongKindReturn && ctx.r18.s32 == kKindPlayers &&
      nhl::user_music::HasGoalHorn(ctx.r22.s32) && Unset(ctx.r25.u32) &&
      Unset(ctx.r25.u32 + kSongToHorn))
    ctx.r3.u64 = kKindNoMusic;
}

// Its order.
REX_EXTERN(__imp__sub_82A0D878);
extern "C" REX_FUNC(sub_82A0D878) {
  const bool horn = static_cast<uint32_t>(ctx.lr) == kHornOrderReturn;
  __imp__sub_82A0D878(ctx, base);
  if (horn && t_injected) ctx.r3.u64 = 0;
}

// The playlist of a name (r4). The horns' are answered here, so no enumeration has to list them.
REX_EXTERN(__imp__sub_835FAC90);
extern "C" REX_FUNC(sub_835FAC90) {
  const uint32_t name = ctx.r4.u32;
  if (REX_LOAD_U16(name) != 1) {
    __imp__sub_835FAC90(ctx, base);
    return;
  }
  int team = 0;
  for (uint32_t i = 5; i < 7; ++i) {
    const uint16_t c = REX_LOAD_U16(name + 2 * i);
    if (c < '0' || c > '9') break;
    team = team * 10 + (c - '0');
  }
  static uint32_t records[kTeams] = {};
  ctx.r3.u64 = 0;
  if (team >= kTeams) return;
  if (!records[team]) records[team] = REX_KERNEL_MEMORY()->SystemHeapAlloc(kLookupSize);
  if (!records[team]) return;
  // assumed: the game takes index 0 and a record that holds only the name.
  std::memset(Guest(records[team]), 0, kLookupSize);
  PutName(Guest(records[team]) + kLookupName, team);
  ctx.r3.u64 = records[team];
  REXLOG_INFO("[music] goal horn of team {}: playlist lookup answered", team);
}
