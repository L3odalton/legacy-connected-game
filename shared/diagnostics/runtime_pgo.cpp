// See runtime_pgo.h.
#include "shared/diagnostics/runtime_pgo.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdlib>
#include <filesystem>
#include <thread>

#include <rex/logging.h>

namespace nhl::pgo {
void WriteRuntimeProfileOnRequest() {
  const char* f = std::getenv("NHL_PGO_RUNTIME_DUMP");
  if (!f || !*f) return;
  // The profile runtime is linked into the DLL, with counters of its own.
  const auto write = reinterpret_cast<int (*)()>(
      GetProcAddress(GetModuleHandleW(L"rexruntime.dll"), "__llvm_profile_write_file"));
  if (!write) {
    REXLOG_WARN("[pgo] rexruntime.dll is not an instrumented build");
    return;
  }
  std::thread([write, path = std::filesystem::path(f)] {
    std::error_code ec;
    while (!std::filesystem::exists(path, ec)) Sleep(500);
    const int failed = write();
    REXLOG_INFO("[pgo] runtime profile {}", failed ? "NOT written" : "written");
    rex::ShutdownLogging();
    TerminateProcess(GetCurrentProcess(), failed ? 1u : 0u);
  }).detach();
}
}  // namespace nhl::pgo
