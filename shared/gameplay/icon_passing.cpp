// Icon passing in the game (see icon_passing.h).
//
//   sub_8360FB10(input, pad index, out)      captures a local pad for the input record: the setting is
//                                            added there, only while RT is down.
//   sub_8360E5B0(controller, pad)            gives a merged pad to its controller on every copy
//                                            (hooked in online/client/diagnostics/probe.cpp -> OnPad).
//                                            The action tests of the simulation read what is stored here.
//   sub_8342FD70(passer, strength, type)     passes. It asks sub_8342D238 for {receiver, stick angle};
//                                            an ordinary pass goes on to sub_8342F500 with the receiver.
//   sub_8342F500(passer, receiver, strength, type)  aims with the receiver's lead and launches;
//                                            type 1 along the ice, 2 a saucer pass. Without a strength the
//                                            distance takes its place, as in every pass of the CPU.
//   sub_83521B18(player, state)              a human's pass: keeps the strength RT made and passes with it.

#include "shared/gameplay/icon_passing.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <utility>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/match/scorer_banner.h"
#include "online/client/netplay/sim_pass.h"
#include "shared/diagnostics/icon_pass_driver.h"
#include "shared/renderer/core/nhl_settings.h"

REX_EXTERN(__imp__sub_8360FB10);
REX_EXTERN(__imp__sub_8342FD70);
REX_EXTERN(__imp__sub_8342D238);
REX_EXTERN(__imp__sub_83521B18);

namespace nhl::icon_passing {
namespace {
using Clock = std::chrono::steady_clock;

constexpr uint32_t kCarrier = 0x83C85EE0;   // the skater with the puck, 0 loose
constexpr uint32_t kLaunched = kCarrier + 824;  // the receiver of the last pass
constexpr uint32_t kTeams = 0x83C1D26C;     // two teams; +424 the players on the ice, 0 the goalie
constexpr uint32_t kPuck = 0x83C1D274;      // +180 whose it is, as in a player's +57
constexpr uint32_t kSettings = 0x83C1D218;  // -> the gameplay settings; +328 manual passing
constexpr uint32_t kManualToo = 0x83CC644D;
constexpr uint32_t kOwnSaucers = 0x83C8CDFC;  // gUseContextualSaucers: the game lifts passes by itself; 0 never, 2 also a human's
// A player: +40 kind (0 skater, 1 goalie), +48 team, +57 team * 20 + roster place,
// +80 animation, +556 place in the lineup (0-11, 128 up: the CPU), +2928 a goalie: 4 the puck is on his stick.
constexpr int kPads = 12;

// Simulation thread only. Every copy steps these with the same pads.
struct Pad {
  State state;
  Deal deal;
  uint32_t pauses = 0;  // begun up to the last step
  uint32_t tick = 0;  // of the last step, and what it answered
  uint16_t out = 0;
};
Pad g_pads[kPads];
uint32_t g_tick = 1;
uint32_t g_pauses = 0;
uint32_t g_receiver = 0;  // while a chosen pass runs: what sub_8342D238 answers

// The local players' icons, for the screen.
struct Aim {
  int player[6] = {-1, -1, -1, -1, -1, -1};
  std::array<uint16_t, 6> icon{};
  uint16_t pressed = 0;
  float held = 0;
  Clock::time_point when;
};
std::mutex g_mutex;
Aim g_aims[kPads];
struct Head {
  scorer_banner::ScreenPoint at;
  Clock::time_point when;
};
Head g_heads[40];
constexpr auto kFresh = std::chrono::milliseconds(150);

std::atomic<int> g_setting{-1};

bool Valid(uint32_t p) { return p >= 0x40000000u && p < 0xC0000000u && !(p & 3); }

bool Paused(uint8_t* base) { return ReadPlayState(base).substate == 3; }

// As the game asks before a goalie may pass (sub_8348CB00): not while he covers the puck.
bool OnHisStick(uint8_t* base, uint32_t goalie) {
  const uint32_t puck = REX_LOAD_U32(kPuck);
  return REX_LOAD_U32(goalie + 2928) == 4 && Valid(puck) && int32_t(REX_LOAD_U32(puck + 180)) == int8_t(REX_LOAD_U8(goalie + 57));
}

// The passer's teammates and their buttons, each tick anew: a line change or the end of a penalty can put
// others on the ice while RT is down. The game changes the list only when the new one steps on.
void FindMates(uint8_t* base, Pad& pad, uint32_t passer) {
  const uint32_t team = REX_LOAD_U8(passer + 48);
  if (team > 1) return;
  const uint32_t players = REX_LOAD_U32(kTeams + 4 * team);
  if (!Valid(players)) return;
  std::array<uint32_t, 6> on_ice{};
  int own = -1;
  for (int i = 0; i < 6; ++i) {
    const uint32_t p = REX_LOAD_U32(players + 424 + 4 * uint32_t(i + 1));
    if (Valid(p) && REX_LOAD_U32(p + 40) == 0 && REX_LOAD_U8(p + 48) == team) on_ice[i] = p;
    if (p == passer) own = i;
  }
  if (own < 0 && REX_LOAD_U32(passer + 40) != 1) return;
  Renew(pad.deal, on_ice, own);
}

void Show(uint8_t* base, const Pad& pad, uint32_t position, bool paused) {
  Aim aim;
  if (pad.state.phase == State::kAiming && !paused)
    for (int i = 0; i < 6; ++i)
      if (pad.deal.icon[i] && pad.deal.player[i]) aim.player[i] = int8_t(REX_LOAD_U8(pad.deal.player[i] + 57));
  aim.icon = pad.deal.icon;
  aim.pressed = pad.state.pressed;
  aim.held = std::min(1.0f, float(pad.state.ticks) / kSaucerTicks);
  aim.when = Clock::now();
  std::lock_guard lock(g_mutex);
  g_aims[position] = aim;
}
}  // namespace

bool Allowed() {
  static const bool allowed = [] {
    const char* v = std::getenv("NHL_ICON_PASSING_ALLOWED");
    return !v || *v != '0';
  }();
  return allowed;
}

bool Enabled() {
  if (!Allowed()) return false;
  int s = g_setting.load(std::memory_order_relaxed);
  if (s < 0) {
    const char* v = std::getenv("NHL_ICON_PASSING");  // tests: 0 or 1 instead of the setting
    s = v && *v ? *v == '1' : nhl::LoadBool("icon_passing", true);
    g_setting.store(s);
  }
  return s == 1;
}

void SetEnabled(bool on) {
  g_setting.store(on);
  nhl::SaveSetting("icon_passing", on ? "1" : "0");
}

void OnPad(uint8_t* base, uint32_t controller, uint32_t at, uint32_t position, uint32_t code) {
  if (position >= kPads) return;
  icon_pass_driver::Tape(base, g_tick, position, at);
  Pad& pad = g_pads[position];
  const uint8_t dpad = REX_LOAD_U8(at + 2);  // the flag is ours: the game never sees it
  if (dpad & kFlag) REX_STORE_U8(at + 2, dpad & ~kFlag);
  if (pad.tick == g_tick) {
    REX_STORE_U16(at, pad.out);
    return;
  }
  Input in;
  in.buttons = REX_LOAD_U16(at);
  in.on = dpad & kFlag;
  const uint32_t scheme = REX_LOAD_U32(controller + 12);  // masks by action, from +4: 3 pass, 4 saucer pass
  in.skill_stick = scheme && REX_LOAD_U16(scheme + 10) == kRT && REX_LOAD_U16(scheme + 12) == 0x2;
  const uint32_t carrier = REX_LOAD_U32(kCarrier);
  in.puck = Valid(carrier) && REX_LOAD_U8(carrier + 556) == position &&
            (REX_LOAD_U32(carrier + 40) == 0 || OnHisStick(base, carrier));
  in.paused = Paused(base);
  in.cut = pad.pauses != g_pauses;
  if (!in.paused) pad.pauses = g_pauses;
  const uint32_t settings = REX_LOAD_U32(kSettings);
  in.manual = REX_LOAD_U8(kManualToo) || (settings && REX_LOAD_U32(settings + 328));

  const bool local = code != 0xFFFFFFFFu && !(code & 0xFF00);
  if (local && icon_pass_driver::On()) icon_pass_driver::Look(base, position, in.puck, in.paused);

  // The buttons are dealt when RT goes down and stay with the places until the pass.
  if (pad.state.phase == State::kIdle || pad.state.phase == State::kSpent) pad.deal = {};
  const Deal dealt = pad.deal;
  if (in.puck && !in.paused && (in.buttons & kRT || pad.state.phase == State::kPassing || pad.state.phase == State::kAiming))
    FindMates(base, pad, carrier);
  for (int i = 0; i < 6; ++i)
    if (pad.deal.player[i]) in.mates |= pad.deal.icon[i];
  if (local && icon_pass_driver::On() && pad.state.phase == State::kAiming) icon_pass_driver::Dealt(base, dealt, pad.deal);

  const auto before = pad.state.phase;
  const uint16_t out = Step(pad.state, in);
  pad.tick = g_tick, pad.out = out;
  if (out != in.buttons) REX_STORE_U16(at, out);
  if (local && icon_pass_driver::On()) icon_pass_driver::Seen(in.buttons, out, pad.state.phase);
  if (local && (pad.state.phase == State::kAiming || before == State::kAiming)) Show(base, pad, position, in.paused);
}

static const char* Name(uint16_t button) {
  return button == kA ? "A" : button == kB ? "B" : button == kX ? "X" : button == kY ? "Y" : "RB";
}

// The teammate a human's pass goes to, 0: the game chooses.
static uint32_t Chosen(uint8_t* base, uint32_t passer, bool* saucer) {
  const uint32_t position = REX_LOAD_U8(passer + 556);
  if (position >= kPads) return 0;
  const Pad& pad = g_pads[position];
  if (pad.state.phase != State::kPassing || !pad.state.request) return 0;
  const uint32_t mate = Receiver(position, pad.state.request);
  if (!Valid(mate) || mate == passer) return 0;
  *saucer = pad.state.saucer;
  return mate;
}

uint32_t Receiver(uint32_t position, uint16_t button) {
  if (position >= kPads) return 0;
  const Deal& deal = g_pads[position].deal;
  for (int i = 0; i < 6; ++i)
    if (deal.icon[i] == button) return deal.player[i];
  return 0;
}

namespace {
// While it lives, a pass is made as the CPU's are: the speed comes from the distance and the receiver's
// way (sub_8340D0A8 in sub_8342E8B0), not from how far RT was down, and the game does not lift it by itself.
// Every copy does the same at the same call: simulation thread, from the simulated pad.
class GamesOwnStrength {
 public:
  explicit GamesOwnStrength(uint8_t* base) : base(base), manual_at(REX_LOAD_U32(kSettings)) {
    saucers = REX_LOAD_U32(kOwnSaucers);
    REX_STORE_U32(kOwnSaucers, 0);
    if (!manual_at) return;
    manual = REX_LOAD_U32(manual_at + 328), too = REX_LOAD_U8(kManualToo);
    REX_STORE_U32(manual_at + 328, 0);
    REX_STORE_U8(kManualToo, 0);
  }
  ~GamesOwnStrength() {
    REX_STORE_U32(kOwnSaucers, saucers);
    if (!manual_at) return;
    REX_STORE_U32(manual_at + 328, manual);
    REX_STORE_U8(kManualToo, too);
  }

 private:
  uint8_t* base;
  uint32_t manual_at, saucers = 0, manual = 0;
  uint8_t too = 0;
};

float Float(uint8_t* base, uint32_t at) { return std::bit_cast<float>(REX_LOAD_U32(at)); }

float Apart(uint8_t* base, uint32_t a, uint32_t b) {
  const uint32_t at = REX_LOAD_U32(a + 32), to = REX_LOAD_U32(b + 32);
  if (!Valid(at) || !Valid(to)) return 0;
  return std::hypot(Float(base, to + 48) - Float(base, at + 48), Float(base, to + 56) - Float(base, at + 56));
}
}  // namespace

// The pads' player `position` called his pass off: true once, for the first pass action after it.
static bool TakeCancel(uint32_t position) {
  return position < kPads && std::exchange(g_pads[position].state.cancel, false);
}

void BeforeATick() { ++g_tick; }

void PauseBegins() { ++g_pauses; }

void StartMatch() {
  g_pauses = 0;
  for (Pad& pad : g_pads) pad = {};
}

void OnIndicators(PPCContext& ctx, uint8_t* base, uint32_t view) {
  bool wanted[40] = {};
  bool any = false;
  const auto now = Clock::now();
  {
    std::lock_guard lock(g_mutex);
    for (const Aim& aim : g_aims) {
      if (now - aim.when > kFresh) continue;
      for (const int player : aim.player)
        if (player >= 0 && player < 40) any = wanted[player] = true;
    }
  }
  if (!any) return;
  for (int player = 0; player < 40; ++player) {
    if (!wanted[player]) continue;
    const auto head = scorer_banner::HeadOnScreen(ctx, base, view, player);
    if (!head) continue;
    std::lock_guard lock(g_mutex);
    g_heads[player] = {*head, now};
  }
}

int Shown(std::array<Icon, 8>& icons) {
  const auto now = Clock::now();
  int n = 0;
  std::lock_guard lock(g_mutex);
  for (const Aim& aim : g_aims) {
    if (now - aim.when > kFresh) continue;
    for (int i = 0; i < 6 && n < int(icons.size()); ++i) {
      const int player = aim.player[i];
      if (player < 0 || player >= 40 || now - g_heads[player].when > kFresh) continue;
      const bool pressed = aim.pressed == aim.icon[i];
      icons[size_t(n++)] = {aim.icon[i], g_heads[player].at.x, g_heads[player].at.y, pressed ? aim.held : 0, pressed};
    }
  }
  if (icon_pass_driver::On()) icon_pass_driver::Drawn(n);
  return n;
}

}  // namespace nhl::icon_passing

extern "C" REX_FUNC(sub_8360FB10) {
  const uint32_t out = ctx.r5.u32;
  __imp__sub_8360FB10(ctx, base);
  if (nhl::icon_pass_driver::On()) nhl::icon_pass_driver::Play(base, out);
  if ((REX_LOAD_U16(out) & nhl::icon_passing::kRT) && nhl::icon_passing::Enabled())
    REX_STORE_U8(out + 2, REX_LOAD_U8(out + 2) | nhl::icon_passing::kFlag);
}

extern "C" REX_FUNC(sub_8342D238) {
  const uint32_t passer = ctx.r3.u32, out = ctx.r4.u32, mate = nhl::icon_passing::g_receiver;
  __imp__sub_8342D238(ctx, base);
  if (!mate) return;
  REX_STORE_U32(out, mate);
  // Pinned at the boards a human kicks the puck by the angle alone, the stick's: the one to the teammate.
  rex::CallFrame to(ctx);
  to.ctx.r1.u32 -= 0x70;
  to.ctx.r3.u64 = out + 4;
  to.ctx.r4.u64 = passer;
  to.ctx.r5.u64 = mate;
  sub_8337F178(to.ctx, base);
}

extern "C" REX_FUNC(sub_8342FD70) {
  using namespace nhl::icon_passing;
  const uint32_t passer = ctx.r3.u32;
  bool saucer = false;
  const uint32_t mate = ctx.r5.u32 == 1 ? Chosen(base, passer, &saucer) : 0;
  if (!mate) return __imp__sub_8342FD70(ctx, base);

  // In some moves (sub_8332DD68: pinned at the boards) no pass is launched. The game begins a kick, along the ice.
  bool kick = false;
  {
    rex::CallFrame ask(ctx);
    ask.ctx.r1.u32 -= 0x70;
    ask.ctx.r3.u64 = REX_LOAD_U32(passer + 80);
    sub_8332DD68(ask.ctx, base);
    kick = ask.ctx.r3.u32 & 0xFF;
  }
  const bool goalie = REX_LOAD_U32(passer + 40) == 1;  // his passes stay on the ice, the game's rule
  const bool lifted = saucer && !kick && !goalie;
  {
    const GamesOwnStrength own(base);
    if (!kick) ctx.f1.f64 = 0;
    if (lifted) {
      ctx.r4.u64 = mate;
      ctx.r5.u64 = 2;
      sub_8342F500(ctx, base);
    } else {
      g_receiver = mate;
      __imp__sub_8342FD70(ctx, base);
      g_receiver = 0;
    }
  }
  if (!(ctx.r3.u32 & 0xFF)) return;  // asked again until the puck has left the stick
  if (kick && nhl::icon_pass_driver::On()) nhl::icon_pass_driver::Kicked(base, passer, mate);
  if (kick)
    REXLOG_INFO("[icon-pass] player {} kicks towards {}", int8_t(REX_LOAD_U8(passer + 57)), int8_t(REX_LOAD_U8(mate + 57)));
  else
    REXLOG_INFO("[icon-pass] player {}{} to {} by {}{}, launched to {}, {:.1f} m away, speed {:.2f}", int8_t(REX_LOAD_U8(passer + 57)), goalie ? " (goalie)" : "",
                int8_t(REX_LOAD_U8(mate + 57)), Name(g_pads[REX_LOAD_U8(passer + 556)].state.request), lifted ? " saucer" : "", REX_LOAD_U32(kLaunched) == mate ? "him" : "another",
                Apart(base, passer, mate), Float(base, kCarrier + 752));
}

// Called off: the game forgets the strength as it does for its own cancel (action 33, LB), which it does not get to
// see, since LB is also a deke.
extern "C" REX_FUNC(sub_83521B18) {
  if (!nhl::icon_passing::TakeCancel(REX_LOAD_U8(ctx.r3.u32 + 556))) return __imp__sub_83521B18(ctx, base);
  const uint32_t state = ctx.r4.u32;
  REX_STORE_U32(state + 72, REX_LOAD_U32(state + 72) & ~2u);
  REX_STORE_U32(state + 112, 3);
  for (uint32_t at = 116; at <= 144; at += 4) REX_STORE_U32(state + at, 0);
  ctx.r3.u64 = 0;
}
