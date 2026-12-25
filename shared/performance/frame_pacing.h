// Guest frame-rate cap (see shared/performance/frame_pacing.cpp).

#pragma once

#include <cstdint>

namespace nhl::frame_pacing {

// Applies a frame-rate cap: 0 = Console (the game's interval at 60 Hz), -1 =
// uncapped, otherwise frames per second; capped is a frame limiter at the swap
// (NHL_FRAME_LIMITER=0: by the vblank, Console = pass-through). NHL_FPS_CAP overrides `fps_cap`. Sets
// the SDK guest_vblank_rate cvar, so it must run before the GPU is set up.
// Also picks the present mode from the `vsync` cvar, which must be loaded before.
// Lockstep netplay retains its original pacing.
void Configure(int32_t fps_cap);

// Called on the game thread at the start of D3D Swap (sub_827F0F38): holds the
// frame until its slot when a frame limiter is active, or until the display has
// taken the last frame when V-Sync is the clock.
void BeforeSwap();

// True while a match is being played: the game presents at interval 1 in
// gameplay and 2 in its menus (read before the cap rewrites it).
bool InGameplay();

// The frame rate the game aims at now: the cap, or the display's rate where that is the limit
// (V-Sync, or no cap). 0 when neither is known.
double TargetFps();

}  // namespace nhl::frame_pacing
