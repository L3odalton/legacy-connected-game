// Versus/HUT on the relay: the input send clock keeps to wall time, so a stall no longer makes
// a burst of stale inputs that runs both games at 2x and then mutes the player for seconds
// (on by default, NHL_VERSUS_PACE=0 off; documentation/archive/netcode-research/l5-post-hold-silence.md).
//
// NetGameDist sends an input when InputCheck sub_82583C78 reports a send delay of 0, the delay
// being max(0, uInpNext - now). Each accepted send adds the rate (34 ms) to uInpNext. Peer
// hosted, the send then clamps uInpNext to [now + rate/2, now + 2 rate] (0x82582B9C-0x82582BC8)
// and InputCheck holds the builder back while too many sends are unconsumed (0x82583D80). In
// server mode (dist+0x5E0, the relay) both are skipped:
// - after any stall (a PC hitch at a faceoff, a network outage) uInpNext is far behind now, so
//   every pass builds another input until the debt is paid: about 14 inputs after a 0.45 s
//   hitch, 550-650 after a 4 s outage. The relay queues them and runs catch-up rounds (both
//   games at 2x) until its queue is down to 4;
// - the send itself refuses inputs while the 64-entry send ring is full (-2 before the clock
//   update), so the builder spins and queues them on the game side;
// - every accepted input was charged 34 ms, so after a long burst uInpNext is seconds ahead
//   and the player sends nothing (the relay repeats the last input) until wall time catches up.
// Production 2026-12-15: every 2-player relay game ran 200-800 catch-up rounds, 0 in team
// games; a 3.4 s outage gave 644 (about 20 s at 2x).
//
// This hook, after the original InputCheck, for the 2-player comm (multi flag dist+0x5E4 clear)
// in server mode only:
// - G1: uInpNext more than 3 rates behind now is set to now (one input, then the normal 34 ms);
//   more than 3 rates ahead, to now + rate. Up to 3 extra inputs stay under the relay's catch-up
//   threshold (4 queued), and normal pass jitter never trips it. The relay already covered the missed slots with
//   repeats, so nothing the game simulates is lost; only fewer inputs are sent.
// - G2: while the send would be refused (ring full, or the next slot is the unsent one), the
//   delay reads 10 ("not ready", as the stock check says for a pending send), so no input is
//   built that the dist cannot take.
// - In Versus and HUT the time of each send comes from versus_phase.cpp (in step with the
//   relay's tick) instead of G1, unless NHL_VERSUS_PHASE=0.
// Only what this copy sends changes, and the wire format does not: the relay decides what every
// copy simulates, so patched and unpatched clients can share a match. In peer-hosted games
// (0x5E0 clear) only the window below applies. Team modes are not left out: 0x5E4 reads clear here in Team Play too
// (rig 2026-12-21), so G1 and G2 also apply there; only versus_phase.cpp tells the comms apart.

//
// Peer hosted (0x5E0 clear), the send window (on by default, NHL_VERSUS_WINDOW=0 off):
// InputCheck puts the next send off by half a rate while more own inputs are unconsumed than
// (late + rate) / rate, late being the one-way latency the link measures. An input is out longer
// than that: it waits for the next pass, the way through the server and the other copy's poll.
// With late just under a multiple of the rate the window is one short, sends are put off again
// and again, and that time is never made up: both games stutter at full fps. A GM Connected match
// at 32 ms per input (game speed 30) lost 20-150 ms every 10 s, on both copies in the same
// seconds; ranked games between the same players at 34 ms lost none (2026-12-27).
// The hook raises the dist's minimum window to (late + rate/2 + rate) / rate. The window stays
// the smallest that fits: it also bounds how far one copy runs ahead of the other, and running
// ahead delays that player's own input. The rate, and so the game speed, is unchanged, and so is
// what the copies exchange. Either copy's window holds up both, so both need this.
// Every 30 s: [versus-window] latency, window, inputs held back and the time that cost.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/netplay/versus_phase.h"

REX_EXTERN(__imp__sub_82583C78);
REX_EXTERN(__imp__sub_82583778);

namespace {

constexpr uint32_t kSentIndex = 0x210;   // own sends handed to the link
constexpr uint32_t kSendNext = 0x214;    // next own send entry
constexpr uint32_t kRecvHead = 0x420;
constexpr uint32_t kSendOffset = 0x428;  // send entry = this + received entry (mod 64)
constexpr uint32_t kLate = 0x444;        // one-way latency, ms (the link's stats, +12)
constexpr uint32_t kRate = 0x5A4;        // ms per input (34; 32 at game speed 30 and up)
constexpr uint32_t kWindow = 0x5A8;      // own inputs that may be unconsumed, peer hosted
constexpr uint32_t kMinWindow = 0x5AC;   // its lower bound (stock 1)
constexpr int32_t kMaxWindow = 10;       // its stock upper bound (dist+0x5B0)
constexpr uint32_t kInpNext = 0x5B8;     // uInpNext: when the next input is due
constexpr uint32_t kServerMode = 0x5E0;  // set by the first CombinedInputs packet
constexpr uint32_t kMulti = 0x5E4;       // the team modes' multi comm
constexpr uint32_t kNotReady = 10;       // InputCheck's "a send is pending" delay
// The dist's clock: the function pointer the send and InputCheck call (lis -31783; lwz 15084).
constexpr uint32_t kNowFn = 0x83D93AEC;

bool PaceWanted() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_VERSUS_PACE");
    return !(v && v[0] == '0');
  }();
  return on;
}

bool WindowWanted() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_VERSUS_WINDOW");
    return !(v && v[0] == '0');
  }();
  return on;
}

uint32_t Mod64(uint32_t x) { return uint32_t((int32_t(x) % 64 + 64) % 64); }

uint32_t GuestNow(PPCContext& caller, uint8_t* base) {
  const uint32_t fn = REX_LOAD_U32(kNowFn);
  if (!fn) return 0;
  PPCContext c = caller;
  {
    PPCContext& ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(fn);
  }
  return c.r3.u32;
}

// The send's two refusals (0x82582A3C-0x82582AE4, multi flag clear): the next entry is the
// oldest one the relay has not consumed (ring full), or the one not yet handed to the link.
bool SendWouldRefuse(uint8_t* base, uint32_t dist) {
  const uint32_t next = Mod64(REX_LOAD_U32(dist + kSendNext) + 1);
  const uint32_t oldest = Mod64(REX_LOAD_U32(dist + kRecvHead) + REX_LOAD_U32(dist + kSendOffset) - 1);
  return next == oldest || next == Mod64(REX_LOAD_U32(dist + kSentIndex));
}

struct Counters {
  uint32_t dist = 0;
  uint32_t behind = 0, ahead = 0, held = 0;
  int32_t worst_behind = 0;
  uint32_t logged = 0;
};
Counters g;  // InputCheck runs on the sim thread only

// Peer hosted: what the send window did since `since` (guest ms).
struct WindowStats {
  uint32_t dist = 0, since = 0, last = 0;
  uint32_t held = 0, held_ms = 0;
  int32_t late_min = 0, late_max = 0, window_min = 0, window_max = 0;
};
WindowStats w;

void RaiseWindow(uint8_t* base, uint32_t dist) {
  const int32_t rate = int32_t(REX_LOAD_U32(dist + kRate));
  if (rate <= 0) return;
  const int32_t late = std::clamp(int32_t(REX_LOAD_U32(dist + kLate)), 0, 1000);
  REX_STORE_U32(dist + kMinWindow, uint32_t(std::min((late + rate / 2 + rate) / rate, kMaxWindow)));
}

// After InputCheck; due_before is uInpNext as it was before the call. Peer hosted, InputCheck
// moves it only to hold a send back (or from 0, at the start).
void CountWindow(uint8_t* base, uint32_t dist, uint32_t due_before, uint32_t now) {
  const int32_t late = int32_t(REX_LOAD_U32(dist + kLate)), window = int32_t(REX_LOAD_U32(dist + kWindow));
  if (w.dist != dist || now - w.last > 5000) {  // another match, or a break
    w = WindowStats{dist, now};
    w.late_min = w.late_max = late;
    w.window_min = w.window_max = window;
  }
  w.last = now;
  w.late_min = std::min(w.late_min, late);
  w.late_max = std::max(w.late_max, late);
  w.window_min = std::min(w.window_min, window);
  w.window_max = std::max(w.window_max, window);
  const int32_t moved = int32_t(REX_LOAD_U32(dist + kInpNext) - due_before);
  if (due_before && moved > 0) {
    ++w.held;
    w.held_ms += uint32_t(moved);
  }
  if (now - w.since < 30000) return;
  REXLOG_INFO("[versus-window] {} s: latency {}-{} ms, {} ms per input, window {}-{}, held back {} times, {} ms lost{}",
              (now - w.since) / 1000, w.late_min, w.late_max, REX_LOAD_U32(dist + kRate), w.window_min,
              w.window_max, w.held, w.held_ms, WindowWanted() ? "" : " (stock window)");
  w.dist = 0;
}

}  // namespace

// sub_82583C78(dist, &send_delay, &recv_count): NetGameDistInputCheck.
extern "C" REX_FUNC(sub_82583C78) {
  const uint32_t dist = ctx.r3.u32, send_delay = ctx.r4.u32;
  if (!REX_LOAD_U32(dist + kServerMode)) {
    if (WindowWanted()) RaiseWindow(base, dist);
    const uint32_t due_before = REX_LOAD_U32(dist + kInpNext);
    __imp__sub_82583C78(ctx, base);
    CountWindow(base, dist, due_before, GuestNow(ctx, base));
    return;
  }
  __imp__sub_82583C78(ctx, base);
  if (!send_delay || !PaceWanted() || !REX_LOAD_U32(dist + kServerMode) || REX_LOAD_U32(dist + kMulti))
    return;
  const uint32_t r3 = ctx.r3.u32;
  const int32_t rate = int32_t(REX_LOAD_U32(dist + kRate));
  const uint32_t delay = REX_LOAD_U32(send_delay);
  if (rate <= 0 || delay == kNotReady) return;
  if (g.dist != dist) g = Counters{dist};

  const uint32_t now = GuestNow(ctx, base);
  const uint32_t due = REX_LOAD_U32(dist + kInpNext);
  const int32_t lead = int32_t(due - now);  // < 0: behind wall time
  if (nhl::versus_phase::Active()) {
    const double left = nhl::versus_phase::DueInMs();
    REX_STORE_U32(dist + kInpNext, now + (left > 0.5 ? uint32_t(std::ceil(left)) : 0));
  } else if (lead < -3 * rate) {
    REX_STORE_U32(dist + kInpNext, now);
    ++g.behind;
    if (-lead > g.worst_behind) g.worst_behind = -lead;
    if (g.logged < 40 && -lead >= 300) {
      ++g.logged;
      REXLOG_INFO("[versus-pace] send clock {} ms behind: {} inputs skipped (resets {}, ahead {}, held {})", -lead,
                  -lead / rate, g.behind, g.ahead, g.held);
    }
  } else if (lead > 3 * rate) {
    REX_STORE_U32(dist + kInpNext, now + uint32_t(rate));
    ++g.ahead;
    if (g.logged < 40) {
      ++g.logged;
      REXLOG_INFO("[versus-pace] send clock {} ms ahead: pulled back to one input", lead);
    }
  }
  const int32_t left = int32_t(REX_LOAD_U32(dist + kInpNext) - now);
  uint32_t out = left > 0 ? uint32_t(left) : 0;
  if (out == 0 && SendWouldRefuse(base, dist)) {
    out = kNotReady;
    if (g.held++ % 300 == 0)
      REXLOG_INFO("[versus-pace] send ring full: input held ({} times)", g.held);
  }
  if (out != delay) REX_STORE_U32(send_delay, out);
  ctx.r3.u64 = r3;
}

// sub_82583778(dist, input, len): the 2-player comm's NetGameDistInputLocal; no input = only
// hand queued sends to the link. 1 when the dist took the input.
extern "C" REX_FUNC(sub_82583778) {
  const uint32_t dist = ctx.r3.u32, input = ctx.r4.u32;
  const uint32_t entry = REX_LOAD_U32(dist + kSendNext);
  __imp__sub_82583778(ctx, base);
  if (!input || REX_LOAD_U32(dist + kSendNext) == entry) return;
  nhl::versus_phase::OnSend(entry, nhl::versus_phase::On() && PaceWanted() && REX_LOAD_U32(dist + kServerMode));
}
