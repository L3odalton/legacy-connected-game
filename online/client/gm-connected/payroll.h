// The salary cap in a season with real figures (payroll.cpp).
#pragma once

#include <cstdint>

struct PPCContext;

// Another league is loaded: nothing is known of its clubs yet.
void nhl_payroll_reset();

// A club's money was worked out again (sub_82B5F560); yearly_before: its yearly salaries until then.
void nhl_payroll_recounted(PPCContext& ctx, uint8_t* base, uint32_t team, uint32_t caller, uint32_t yearly_before);

// sub_82B5F9B0(r3 = manager, r4 = team): what is wrong with a club, 0 = nothing. Hooked in gmc_trace.cpp.
void nhl_payroll_club_check(PPCContext& ctx, uint8_t* base);

// sub_82B639C8(r3 = manager, r4 = team): the money a day the game fills a club's roster with. Hooked in gmc_trace.cpp;
// ctx.r3 is the game's answer and becomes ours.
void nhl_payroll_budget(PPCContext& ctx, uint8_t* base, uint32_t manager, uint32_t team);
