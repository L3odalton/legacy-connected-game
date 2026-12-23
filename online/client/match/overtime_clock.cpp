#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include "generated/default/nhllegacy_init.h"

// --- Overtime in real time -------------------------------------------------------------
// sub_83480C10 is the number of ticks the game waits before the next second leaves the game
// clock (sub_83485740 adds it to the clock's +428). 29 is its own value for real time, which
// it uses in the last seconds of a period; elsewhere it follows the period length setting, so
// a five-minute overtime passes in a fraction of that.
// NHL_OT_REALTIME=1: the overtime of five minutes (sub_833159B0, the game's own test for it;
// shared/gameplay/overtime.cpp plays it 3 on 3) runs in real time from its first second.
// It is sim state: every copy of a match needs the same setting.
REX_EXTERN(__imp__sub_83480C10);
extern "C" REX_FUNC(sub_83480C10) {
  static const bool on = [] {
    const char* v = std::getenv("NHL_OT_REALTIME");
    const bool b = v && *v == '1';
    if (b) REXLOG_INFO("[overtime] the five-minute overtime runs in real time");
    return b;
  }();
  // The game's own special cases stay: a forced clock rate (0x83C98D70) and game mode 5.
  if (on && REX_LOAD_U32(0x83C87508 + 432) == 3 && REX_LOAD_U32(0x83C98D70) == 0 &&
      REX_LOAD_U32(REX_LOAD_U32(0x83BFE998) + 56) != 5 && REX_LOAD_U32(0x83C1D218) != 0) {
    const auto r3 = ctx.r3.u64;
    const auto r11 = ctx.r11.u64;
    sub_833159B0(ctx, base);
    const bool five_minutes = (ctx.r3.u32 & 0xFF) != 0;
    ctx.r3.u64 = r3;
    ctx.r11.u64 = r11;
    if (five_minutes) {
      ctx.r3.u64 = 29;
      return;
    }
  }
  __imp__sub_83480C10(ctx, base);
}
