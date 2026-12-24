// The developer aids of the Windows build that are left out here, because the system's own tools
// do the same: perf (cp_prof.cpp, cpu_sampler.cpp), a debugger's watchpoints (dev_watch.cpp),
// Xvfb (headless.cpp). audio_probe.cpp has nothing the rest of the game calls.

#include <cstdint>
#include <mutex>
#include <string>

#include <rex/ppc/context.h>
#include <rex/system/thread_state.h>

#include "shared/diagnostics/cp_prof.h"
#include "shared/diagnostics/dev_watch.h"
#include "shared/diagnostics/headless.h"

namespace nhl::dev {

void CpProfRegister() {}

std::recursive_mutex& DbgHelpMutex() {
  static std::recursive_mutex mutex;
  return mutex;
}
void StartWatch(uint8_t*) {}
bool WatchReads(uint32_t, int) { return false; }

// Only the caller's own return address: the guest's stack is not walked here.
std::string GuestCallers(int) {
  const auto* state = rex::runtime::ThreadState::Get();
  if (!state || !state->context()) return "?";
  char text[16];
  std::snprintf(text, sizeof(text), "lr %08X", uint32_t(state->context()->lr));
  return text;
}

}  // namespace nhl::dev

namespace nhl::headless {
void InstallIfRequested() {}
}  // namespace nhl::headless

namespace nhl {
void ScoreProbeOnFrame() {}  // online/client/diagnostics/score_probe.cpp
}  // namespace nhl

// Placing threads on hybrid processors is the kernel's work, and sleeps are precise without
// asking (shared/performance/cpu_affinity.cpp on Windows).
void rex_pin_pcores_if_hybrid() {}
void rex_request_timer_resolution() {}
