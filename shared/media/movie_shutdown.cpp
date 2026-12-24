// Closing a movie never waits for ever. The game's VP6 decoder frees its picture buffers only when every
// one of them has come back from its decode jobs, and on the rig one never did: the render thread, which
// closes a movie by joining its decode thread, stood still and a joiner lost the server. The jobs no longer
// run (shared/media/vp6_hooks.cpp decodes on the movie's own thread), so all buffers are there; should one
// still be out a second into the teardown, the decoder is left in memory, not waited for.
//
// NHL_TEST_MOVIE_STUCK=1 (rig): every teardown counts as missing a buffer.
#include <chrono>
#include <cstdlib>
#include <thread>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_827BEC68);

namespace {
using Clock = std::chrono::steady_clock;
constexpr auto kGiveUp = std::chrono::seconds(1);

bool TestStuck() {
  static const bool on = std::getenv("NHL_TEST_MOVIE_STUCK") != nullptr;
  return on;
}
}  // namespace

// The decoder's teardown (r3): takes every picture buffer, then frees them all.
extern "C" REX_FUNC(sub_827BEC68) {
  const uint32_t pool = REX_LOAD_U32(ctx.r3.u32);
  const int32_t all = int32_t(REX_LOAD_U32(pool));
  // It releases the last reference (+36) itself.
  const int32_t need = REX_LOAD_U32(pool + 36) && all > 1 ? all - 1 : all;
  const auto start = Clock::now();
  while (int32_t(REX_LOAD_U32(pool + 20)) < need || TestStuck()) {
    if (Clock::now() - start > kGiveUp) {
      REXLOG_WARN("[movie] {} of {} picture buffers never came back: decoder left in memory",
                  need - int32_t(REX_LOAD_U32(pool + 20)), all);
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  __imp__sub_827BEC68(ctx, base);
}
