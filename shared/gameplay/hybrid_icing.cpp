#include <rex/hook.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/gm-connected/season_year.h"
#include "shared/diagnostics/icing_probe.h"
#include "shared/gameplay/hybrid_icing.h"

namespace {
struct Guest {
  uint8_t* base;
  uint8_t Byte(uint32_t address) const { return REX_LOAD_U8(address); }
  uint32_t Word(uint32_t address) const { return REX_LOAD_U32(address); }
};
// The season brings the NHL's rule and the icing setting is Hybrid.
bool Ours(uint8_t* base) { return nhl_season_rule().hybrid_icing && nhl::icing::Hybrid(Guest{base}); }
}  // namespace

// A released puck starts an icing when it is behind the red line. The game lets it go 4 ft early; without them the
// puck has to touch the line (its radius and half the line's width stay in the comparison).
REX_EXTERN(__imp__sub_83475248);
REX_HOOK_RAW(sub_83475248) {
  using namespace nhl::icing;
  const uint32_t buffer = REX_LOAD_U32(kLineBuffer);
  if (Ours(base)) REX_STORE_U32(kLineBuffer, 0);
  const uint32_t place = nhl::icing_probe::Place(base);
  __imp__sub_83475248(ctx, base);
  REX_STORE_U32(kLineBuffer, buffer);
  nhl::icing_probe::Release(base, place);
}

// The rules' icing step, once per rules tick: our goalie test in place of the game's, which looks at his place alone
// and only until the puck crosses the goal line.
REX_EXTERN(__imp__sub_834874C0);
REX_HOOK_RAW(sub_834874C0) {
  using namespace nhl::icing;
  const uint8_t before = REX_LOAD_U8(kPhase), waives = REX_LOAD_U8(kGoalieWaives);
  uint32_t was[7];
  const bool posed = nhl::icing_probe::Pose(base, was);
  const Goalie goalie = waives && Ours(base) ? GoalieGoes(Guest{base}) : Goalie::Stock;
  nhl::icing_probe::Step(base, goalie);
  if (posed) nhl::icing_probe::Back(base, was);
  if (goalie == Goalie::Plays) REX_STORE_U8(kPhase, 0);
  if (goalie != Goalie::Stock) REX_STORE_U8(kGoalieWaives, 0);
  __imp__sub_834874C0(ctx, base);
  REX_STORE_U8(kGoalieWaives, waives);
  nhl::icing_probe::Stepped(base, before);
}

// The call at 834877B0 is already gated on Hybrid, icing eligibility and
// goal-line crossing. Keep the guest's signals, whistle and faceoff handling.
REX_EXTERN(__imp__sub_83487298);
REX_HOOK_RAW(sub_83487298) {
  using nhl::icing::Decision;
  if (!nhl_season_rule().hybrid_icing) return __imp__sub_83487298(ctx, base);
  const auto decision = nhl::icing::Decide(Guest{base});
  if (decision == Decision::Stock) return __imp__sub_83487298(ctx, base);

  rex::CallFrame call(ctx);
  call.ctx.r1.u32 -= 0x70;
  if (decision == Decision::Icing) return sub_83484AA0(call.ctx, base);

  if (decision == Decision::Wave) REX_STORE_U8(nhl::icing::kPhase, 0);
  call.ctx.r3.u64 = 1;
  call.ctx.r4.u64 = decision == Decision::Pending;
  sub_83484E60(call.ctx, base);
}
