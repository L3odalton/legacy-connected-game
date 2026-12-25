// Guest frame-rate cap (fps_cap setting / NHL_FPS_CAP=<fps|-1>).
//
// The game caps itself through the 360 D3D presentation interval, not a timer
// of its own: D3D Swap (sub_827F0F38) packs the device's PRESENTINTERVAL render
// state (device+14000) into bits 8-11 of a swap descriptor and queues
// sub_827F0D88 to run when the GPU reaches the swap. That function computes the
// vblank the flip may happen on (last flip vblank + interval) and queues the
// flip; the vblank interrupt (sub_827F0C58) performs it and wakes the waiting
// Present. NHL Legacy uses interval 2 in menus (30 fps at the 60 Hz guest
// vblank) and 1 in gameplay.
//
// A cap (and Console, 0) is a frame limiter: the guest vblank runs as when
// uncapped (1000 Hz, interval 1, an early vblank once a flip is queued) and the
// game thread waits in D3D Swap (sub_827F0F38) until the frame's slot (last
// slot + 1/cap; Console: the game's interval / 60 s, so 60 fps in play and 30
// in menus). Waiting on the GPU thread instead let the game thread run frames
// ahead in bursts: cutscenes played at half speed with stuttering audio. A late frame is shown as soon as it is ready. Capping by the vblank
// instead (a vblank at a multiple of the cap) made a frame 1 ms late wait for
// the next vblank: at 60 fps a 17 ms frame became 33 ms, a 3060 Ti at 1440p
// near 16.7 ms a frame dropped to 45 fps (a player's log, 2026-12-09).
// NHL_FRAME_LIMITER=0 restores the vblank cap (Console: the game's own pacing).
// Uncapped = interval 1 at a 1000 Hz vblank, no wait.
//
// V-Sync on presents through a FIFO swapchain, which is a clock of its own. Two
// clocks at nearly the same rate drift through each other and drop or repeat a
// frame each time they cross, so only one paces the game (PickClock): the display
// when the cap is at or above its refresh rate, or there is no cap; the limiter
// below that, following the display's measured refresh where the cap is a whole
// fraction of it (60 on 120 Hz). V-Sync off: the limiter alone, or nothing.
//
// Simulation speed does not follow the frame rate: the game times play from
// the guest clock. Checked with CPU-vs-CPU Play Now games: the game clock ran
// 6.0 game-s per real second at the stock cap and with a 120 fps cap while the
// frame rate moved between 65 and 99 fps.
//

#include "shared/performance/frame_pacing.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define NHL_CPU_PAUSE() _mm_pause()
#else
#define NHL_CPU_PAUSE() ((void)0)
#endif

#include "generated/default/nhllegacy_init.h"
#include "online/client/netplay/netplay.h"
#include "shared/renderer/core/nhl_present_pacing.h"

#include <rex/cvar.h>
#include <rex/graphics/graphics_system.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ui/presenter.h>

REXCVAR_DECLARE(int32_t, guest_vblank_rate);
REXCVAR_DECLARE(bool, vsync);
REXCVAR_DECLARE(bool, gpu_wait_yield);
REXCVAR_DECLARE(int32_t, vulkan_present_sync);

namespace {

constexpr uint32_t kIntervalShift = 8;
constexpr uint32_t kIntervalMask = 0xFu << kIntervalShift;
constexpr int32_t kVblanksPerFrame = 2;
constexpr int32_t kMaxVblankRate = 1000;

// -1 = leave the guest's interval alone.
int32_t g_interval = -1;

// Uncapped: fire a guest vblank as soon as a flip is queued. The GPU waits for
// the previous flip before it renders the next frame (a WAIT_REG_MEM on the
// flip flag that the vblank interrupt clears), so with 1000 Hz vblanks every
// frame stalled the command processor for 0.5 ms on average, up to 1.9 ms:
// measured 150-180 ms per second of its time. NHL_EARLY_VBLANK=0 disables.
bool g_early_vblank = false;

// Uncapped menus: the game asks for interval 2 (30 fps) in menus, and Uncapped
// turned that into 220-550 fps of menu frames nobody can see, a full core or
// more of render work. There Uncapped waits 7 of the 1000 Hz vblanks per frame
// instead (~143 fps). Gameplay (interval 1) stays uncapped.
// NHL_MENU_UNCAPPED=1 restores the old behavior.
constexpr uint32_t kUncappedMenuInterval = 7;
bool g_uncapped_menus_capped = false;

// The interval the game asked for in its last swap (0 before the first).
std::atomic<uint32_t> g_guest_interval{0};

// Frame limiter (see the top): > 0 = frames per second; kConsoleCap = the
// game's interval at 60 Hz; 0 = off.
constexpr int32_t kConsoleCap = -60;
int32_t g_limit = 0;
bool g_uncapped = false;

// What holds the game thread back in D3D Swap.
enum class Clock {
  kNone,            // nothing (uncapped, V-Sync off)
  kTimer,           // the limiter's timer
  kTimerOnDisplay,  // the timer, at every Nth refresh of the display
  kDisplay,         // the FIFO swapchain
};
struct Pace {
  Clock clock = Clock::kNone;
  double fps = 0.0;       // the cap, 0 = none
  int32_t refreshes = 1;  // display refreshes per frame (kTimerOnDisplay)
};

// The display paces the game now (read by the swap queue hook below).
std::atomic<bool> g_display_is_clock{false};

// Waits until `until`: sleeps on a high-resolution timer (Windows 10 1803+; wine/Proton
// have it too, else Sleep(1)) until shortly before, then spins, so the flip lands within
// tens of microseconds of its slot. How long before is how late this PC's timer wakes:
// the latest wake-up of the last second or so and a little more. A fixed 1.5 ms spun
// away 9 % of a core at 60 fps. NHL_LIMIT_SPIN_US=<n> fixes it (1500 = as before).
constexpr auto kLimitSpin = std::chrono::microseconds(1500);  // the most, and the first
constexpr auto kLimitSpinMin = std::chrono::microseconds(100);

std::chrono::nanoseconds FixedLimitSpin() {
  static const auto fixed = [] {
    const char* e = std::getenv("NHL_LIMIT_SPIN_US");
    return std::chrono::nanoseconds(e && *e ? std::strtoll(e, nullptr, 10) * 1000 : -1);
  }();
  return fixed;
}

void WaitUntil(std::chrono::steady_clock::time_point until) {
  thread_local HANDLE timer = CreateWaitableTimerExW(
      nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  const std::chrono::nanoseconds fixed = FixedLimitSpin();
  thread_local std::chrono::nanoseconds spin =
      fixed.count() >= 0 ? fixed : std::chrono::nanoseconds(kLimitSpin);
  for (;;) {
    const auto left = until - std::chrono::steady_clock::now();
    if (left <= std::chrono::nanoseconds::zero()) return;
    if (left > spin) {
      const auto sleep = left - spin;
      LARGE_INTEGER due;
      due.QuadPart = -std::max<LONGLONG>(
          1, std::chrono::duration_cast<std::chrono::nanoseconds>(sleep).count() / 100);
      if (!(timer && SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0) &&
            WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0)) {
        Sleep(1);
      }
      if (fixed.count() < 0) {
        const auto late = std::chrono::steady_clock::now() - (until - spin);
        spin = std::clamp<std::chrono::nanoseconds>(
            std::max<std::chrono::nanoseconds>(late + late / 4, spin - spin / 64),
            kLimitSpinMin, kLimitSpin);
      }
      continue;
    }
    NHL_CPU_PAUSE();
  }
}

// Holds the swap until the frame's slot. A frame on time keeps the slots even
// (the next slot is this one + period, so the average is the cap exactly); a
// frame later than a whole period starts the slots again from now (no burst of
// catch-up frames after a hitch).
void LimitFrame(std::chrono::nanoseconds period) {
  using clock = std::chrono::steady_clock;
  static clock::time_point slot{};
  const auto now = clock::now();
  if (slot == clock::time_point{} || now - slot > period) {
    slot = now;  // first frame, or late by more than a frame: show it now
    return;
  }
  slot += period;
  WaitUntil(slot);
}

// Behind the display's clock, in case its presents don't wait (V-Sync forced off in
// the driver, a covered window): holds the average to a little above the refresh
// rate. A frame may come up to two periods early, so the uneven frames of a working
// FIFO after a hitch pass, and there is still only one clock.
void LimitFrameLoosely(std::chrono::nanoseconds period) {
  using clock = std::chrono::steady_clock;
  static clock::time_point slot{};
  slot = std::max(slot + period, clock::now() - 2 * period);
  WaitUntil(slot);
}

Pace PickClock(const rex::ui::Presenter::DisplayTiming& display) {
  Pace pace;
  if (g_uncapped) {
    pace.clock = display.vsync ? Clock::kDisplay : Clock::kNone;
    return pace;
  }
  const uint32_t asked = std::max(1u, g_guest_interval.load(std::memory_order_relaxed));
  pace.fps = g_limit == kConsoleCap ? 60.0 / asked : double(g_limit);
  pace.clock = Clock::kTimer;
  if (!display.vsync || display.refresh_hz <= 0) return pace;
  if (pace.fps >= display.refresh_hz) {
    pace.clock = Clock::kDisplay;
    return pace;
  }
  // The refresh rate is a whole number that may be one off (59 for 59.94).
  const int32_t refreshes = int32_t(std::lround(display.refresh_hz / pace.fps));
  if (refreshes >= 2 &&
      std::abs(display.refresh_hz - refreshes * pace.fps) <= 1.0 + display.refresh_hz * 0.01) {
    pace.clock = Clock::kTimerOnDisplay;
    pace.refreshes = refreshes;
  }
  return pace;
}

// The limiter's period on the display's clock: whole refreshes, plus a small push
// that moves the paints to a quarter into a refresh. Running at the right rate is
// not enough: with paints right at a vertical blank, ordinary jitter puts them on
// either side of it and frames stay up for one refresh too many or too few. Early
// in the refresh leaves the rest of it to the GPU.
std::chrono::nanoseconds DisplayPeriod(const rex::ui::Presenter::DisplayTiming& display,
                                       int32_t refreshes) {
  constexpr double kPaintPhase = 0.25;
  constexpr double kGain = 0.02;
  constexpr double kMaxPushNs = 50'000.0;
  const int64_t refresh = display.vblank_period_ns;
  double push = 0.0;
  if (display.guest_paint_ns) {
    double error =
        kPaintPhase - double((display.guest_paint_ns - display.vblank_ns) % refresh) / double(refresh);
    error -= std::round(error);  // the shorter way round
    push = std::clamp(error * double(refresh) * kGain, -kMaxPushNs, kMaxPushNs);
  }
  return std::chrono::nanoseconds(refresh * refreshes + int64_t(push));
}

void LogClock(const Pace& pace, const rex::ui::Presenter::DisplayTiming& display) {
  static bool logged = false;
  static Pace last;
  static int32_t last_hz = 0;
  if (logged && last.clock == pace.clock && last.fps == pace.fps && last_hz == display.refresh_hz)
    return;
  logged = true;
  last = pace;
  last_hz = display.refresh_hz;
  const std::string cap = pace.fps > 0.0 ? std::to_string(int(std::lround(pace.fps))) : "none";
  switch (pace.clock) {
    case Clock::kDisplay:
      REXLOG_INFO("[frame-pacing] clock: display (V-Sync, {} Hz), cap {}", display.refresh_hz, cap);
      break;
    case Clock::kTimerOnDisplay:
      REXLOG_INFO("[frame-pacing] clock: limiter, cap {}, every {} refreshes of {} Hz", cap,
                  pace.refreshes, display.refresh_hz);
      break;
    case Clock::kTimer:
      REXLOG_INFO("[frame-pacing] clock: limiter, cap {} (V-Sync {}, {} Hz)", cap,
                  display.vsync ? "on" : "off", display.refresh_hz);
      break;
    case Clock::kNone:
      REXLOG_INFO("[frame-pacing] clock: none (uncapped, V-Sync off, {} Hz)", display.refresh_hz);
      break;
  }
}

}  // namespace

namespace nhl::frame_pacing {

void Configure(int32_t fps_cap) {
  if (const char* e = std::getenv("NHL_FPS_CAP"); e && *e) {
    fps_cap = int32_t(std::strtol(e, nullptr, 10));
  }
  // The benchmarks' switch wins over the saved V-Sync, which is loaded after the
  // app has looked at it.
  if (std::getenv("NHL_VK_NO_VSYNC")) REXCVAR_SET(vsync, false);
  // Lockstep advances virtual time once per VdSwap, not per simulation tick.
  // Extra swaps would advance both peers' simulation clocks too quickly.
  if (nhl::netplay::Active()) {
    if (fps_cap != 0) {
      REXLOG_WARN("[frame-pacing] ignoring cap {} in lockstep netplay; "
                  "virtual time advances at each swap", fps_cap);
    }
    // No V-Sync either: presents that wait for a display slower than 60 Hz would
    // slow down the virtual time of both players.
    REXCVAR_SET(vulkan_present_sync, 0);
    REXCVAR_SET(gpu_wait_yield, false);  // 60 Hz vblanks, see below
    return;
  }
  REXCVAR_SET(vulkan_present_sync, REXCVAR_GET(vsync) ? 1 : 2);
  const char* lim = std::getenv("NHL_FRAME_LIMITER");
  const bool limiter = !(lim && *lim == '0');
  // With the 1000 Hz vblanks of the limiter and of Uncapped the GPU's waits for a
  // flip are short, and sleeping through them costs whole refreshes. Paced by slow
  // vblanks they last most of a frame, too long to spin.
  REXCVAR_SET(gpu_wait_yield, limiter || fps_cap < 0);
  if (fps_cap == 0 && !limiter) return;
  int32_t vblank_rate = kMaxVblankRate;
  g_interval = 1;
  if (limiter && fps_cap >= 0) {
    if (fps_cap > kMaxVblankRate) fps_cap = kMaxVblankRate;
    g_limit = fps_cap == 0 ? kConsoleCap : fps_cap;
    const char* e = std::getenv("NHL_EARLY_VBLANK");
    g_early_vblank = !(e && *e == '0');
  } else if (fps_cap > 0) {
    if (fps_cap > kMaxVblankRate) fps_cap = kMaxVblankRate;
    if (fps_cap * kVblanksPerFrame <= kMaxVblankRate) {
      g_interval = kVblanksPerFrame;
    }
    vblank_rate = fps_cap * g_interval;
    if (vblank_rate > kMaxVblankRate) vblank_rate = kMaxVblankRate;
  }
  if (fps_cap < 0) {
    g_uncapped = true;
    const char* e = std::getenv("NHL_EARLY_VBLANK");
    g_early_vblank = !(e && *e == '0');
    const char* m = std::getenv("NHL_MENU_UNCAPPED");
    g_uncapped_menus_capped = !(m && *m == '1');
  }
  REXCVAR_SET(guest_vblank_rate, vblank_rate);
  REXLOG_INFO("[frame-pacing] cap {} -> guest vblank {} Hz, present interval {}{}",
              fps_cap < 0 ? "uncapped" : fps_cap == 0 ? std::string("console") : std::to_string(fps_cap),
              vblank_rate, g_interval, g_limit ? ", frame limiter" : "");
}

void BeforeSwap() {
  if (!g_limit && !g_uncapped) return;
  const auto display = rex::ui::Presenter::GetDisplayTiming();
  const Pace pace = PickClock(display);
  LogClock(pace, display);
  g_display_is_clock.store(pace.clock == Clock::kDisplay, std::memory_order_relaxed);
  rex::ui::Presenter::SetVblankTimingWanted(pace.clock == Clock::kTimerOnDisplay);
  switch (pace.clock) {
    case Clock::kNone:
      break;
    case Clock::kDisplay:
      nhl::graphics::WaitForNextPaint();
      // The cap is at or above the refresh rate here, or there is none.
      if (display.refresh_hz > 0)
        LimitFrameLoosely(std::chrono::nanoseconds(std::llround(0.9e9 / display.refresh_hz)));
      break;
    case Clock::kTimerOnDisplay:
      if (display.vblank_period_ns) {
        LimitFrame(DisplayPeriod(display, pace.refreshes));
        break;
      }
      [[fallthrough]];  // no steady refresh measured (yet)
    case Clock::kTimer:
      // V-Sync at an unknown rate (Linux, macOS): the display may be the slower
      // clock, or as fast as the cap. Following its paints first leaves the timer
      // only what the display doesn't hold back.
      if (display.vsync && display.refresh_hz <= 0) nhl::graphics::WaitForNextPaint();
      LimitFrame(std::chrono::nanoseconds(std::llround(1e9 / pace.fps)));
      break;
  }
}

bool InGameplay() { return g_guest_interval.load(std::memory_order_relaxed) == 1; }

double TargetFps() {
  const auto display = rex::ui::Presenter::GetDisplayTiming();
  // Neither limits in lockstep netplay or without the limiter: the game's own interval does.
  const double fps = g_limit || g_uncapped
                         ? PickClock(display).fps
                         : 60.0 / std::max(1u, g_guest_interval.load(std::memory_order_relaxed));
  const double hz = display.refresh_hz;
  if (fps <= 0.0) return hz;
  return display.vsync && hz > 0.0 ? std::min(fps, hz) : fps;
}

}  // namespace nhl::frame_pacing

// Swap queue (r3 = swap descriptor; interval in bits 8-11).
REX_HOOK_RAW(sub_827F0D88) {
  const uint32_t asked = (ctx.r3.u32 & kIntervalMask) >> kIntervalShift;
  if (g_guest_interval.exchange(asked, std::memory_order_relaxed) != asked) {
    REXLOG_INFO("[frame-pacing] game present interval {}", asked);
    rex::ui::Presenter::SetGuestDrivesUI(asked == 1);
  }
  // With the display as the clock the menus need no cap, and one near the refresh
  // rate (143 fps on 144 Hz) would beat against it.
  const bool capped_menu = g_uncapped_menus_capped && asked > 1 &&
                           !g_display_is_clock.load(std::memory_order_relaxed);
  if (g_interval >= 0) {
    const uint32_t interval = capped_menu ? kUncappedMenuInterval : uint32_t(g_interval);
    const uint32_t desc = ctx.r3.u32;
    ctx.r3.u64 = (desc & ~kIntervalMask) | (interval << kIntervalShift);
  }
  __imp__sub_827F0D88(ctx, base);
  // An early vblank would flip a capped menu frame at once.
  if (g_early_vblank && !capped_menu) rex::graphics::RequestEarlyGuestVblank();
}

// D3D's GPU wait poll (sub_827E2BC8: returns r3=1 while the GPU hasn't caught
// up). On the console it delays ~512 cycles (4 x 8 db16cyc) before reading the
// GPU's read pointer; db16cyc compiles to nothing, so the render thread polled
// in a tight loop. Pauses between polls (~the console's delay) still left the
// guest render thread at 97% of a core at a 60 fps cap (2026-11-06 profile):
// it waits for the GPU, which waits for the vblank, for most of each frame.
// So a wait spins with pauses for its first 50 us (short waits stay exact),
// then sleeps 100 us between polls on a high-resolution timer.
// NHL_GPU_POLL_SLEEP=0 keeps the pause-only spin.
namespace {
constexpr auto kPollSpin = std::chrono::microseconds(50);
constexpr LONGLONG kPollSleep = -1000;  // 100 us, relative, in 100 ns units

bool PollSleepOn() {
  static const bool on = [] {
    const char* e = std::getenv("NHL_GPU_POLL_SLEEP");
    return !(e && *e == '0');
  }();
  return on;
}

// Waits kPollSleep on a per-thread high-resolution timer (Windows 10 1803+).
bool PollSleep() {
  thread_local HANDLE timer = CreateWaitableTimerExW(
      nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  LARGE_INTEGER due;
  due.QuadPart = kPollSleep;
  return timer && SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0) &&
         WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0;
}
}  // namespace

REX_HOOK_RAW(sub_827E2BC8) {
  __imp__sub_827E2BC8(ctx, base);
  thread_local bool waiting = false;
  thread_local std::chrono::steady_clock::time_point wait_start;
  if (ctx.r3.u32 == 0) {
    waiting = false;
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!waiting) {
    waiting = true;
    wait_start = now;
  }
  if (PollSleepOn() && now - wait_start >= kPollSpin && PollSleep()) return;
  for (int i = 0; i < 8; ++i) NHL_CPU_PAUSE();
}
