// shared/app/build_kind.cpp as the dev and as the release build (test_build_kind.ps1).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <windows.h>

#include "shared/app/build_kind.h"

extern std::string g_early;  // read by an initializer of another source

namespace {
int failed = 0;
void Check(const char* what, bool ok) {
  if (!ok) ++failed, std::printf("FAIL %s\n", what);
}
bool Set(const char* name) {
  char b[64];
  const bool c = std::getenv(name) != nullptr, w = GetEnvironmentVariableA(name, b, sizeof b) != 0;
  Check(name, c == w);
  return c;
}
}  // namespace

int main(int, char** argv) {
  namespace kind = nhl::build_kind;
  const bool release = std::strcmp(argv[1], "release") == 0;
  Check("kind", kind::Release() == release);
  Check("line", std::string(kind::Line()) == std::string(argv[1]) + " abc");
  for (const char* name : {"NHL_DEV_PAD", "NHL_NETPLAY", "NHL_DET_SEED", "REX_LOG_FILE", "RINKSIDE_FPS_CAP", "nhl_test_goals"})
    Check(name, Set(name) != release);
  Check("before the other initializers", g_early == (release ? "none" : "set"));
  for (const char* name : {"NHL_ONLINE", "nhl_profile_name", "NHL_OT_REALTIME", "NHLX", "PATH"}) Check(name, Set(name));
  Check("names", kind::TakenVariables().find("NHL_NETPLAY") != std::string::npos == release);
  Check("names of the launcher's", kind::TakenVariables().find("NHL_ONLINE") == std::string::npos);
  // What the game sets itself afterwards counts in both.
  _putenv_s("NHL_DEV_PAD", "spectate");
  Check("set by the game", Set("NHL_DEV_PAD"));
  Check("flags", kind::TakesFlag("user_data_root") && kind::TakesFlag("readback_resolve") != release);
  std::printf("%s: %s\n", argv[1], failed ? "failed" : "ok");
  return failed != 0;
}
