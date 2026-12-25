// The only source that differs between the dev and the release build (build_kind.h). It depends on
// nothing but the system, so that its start-up code can run first.
#include "shared/app/build_kind.h"

#include <cstdlib>
#include <iterator>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
extern "C" char** environ;
#endif

#include "nhl_build_commit.h"  // NHL_BUILD_COMMIT, written by tools/build/commit_header.cmake

#ifndef NHL_RELEASE_BUILD
#define NHL_RELEASE_BUILD 0
#endif

// Before the initializers of the other sources: some of them read the environment.
#ifdef _WIN32
#pragma init_seg(lib)
#define NHL_INIT_FIRST
#else
#define NHL_INIT_FIRST __attribute__((init_priority(101)))
#endif

namespace nhl::build_kind {
namespace {

constexpr bool kRelease = NHL_RELEASE_BUILD != 0;

// tools\build_launcher.py and the launcher's bug report find the kind in the exe by this text.
constexpr const char kMark[] = "NHL_BUILD_KIND=";
#if NHL_RELEASE_BUILD
const char kStamp[] = "NHL_BUILD_KIND=release " NHL_BUILD_COMMIT;
#else
const char kStamp[] = "NHL_BUILD_KIND=dev " NHL_BUILD_COMMIT;
#endif

// What the release build takes. A name goes here only when a player's launcher sets it or a
// player is asked to set it for support; nothing that changes a match or feeds it input.
constexpr std::string_view kVariables[] = {
    // Set by the launcher (nhl/launcher/app/home.cpp, start_game).
    "NHL_SCHEDULE_OFFLINE",
    "NHL_MUSIC_DIR",
    "NHL_USERMUSIC_GAIN",
    "NHL_LC_INTRO",
    "NHL_LC_VERSION",
    "NHL_MENU_SPEED",
    "NHL_ONLINE",
    "NHL_ONLINE_SERVER",
    "NHL_ONLINE_IP",
    "NHL_ONLINE_TUNNEL",
    "NHL_PROFILE_NAME",
    "NHL_OT_REALTIME",
    // Support, and the check of the release build (tools/e2e/release_check.ps1).
    "NHL_LOG_LEVEL",
    "NHL_PIN_PCORES",
    "REX_VULKAN_DEVICE",  // the graphics card, on a PC with two
    "NHL_MUTE",
    "NHL_HEADLESS",
    "NHL_NO_DISPLAY_AWAKE",
};
// The launcher sets the first two.
constexpr std::string_view kFlags[] = {"game_data_root", "user_data_root", "cache_root",
                                         "log_file",       "log_level",      "vulkan_device"};

// Windows' variables have no case.
bool Same(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const auto up = [](char c) { return c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : c; };
    if (up(a[i]) != up(b[i])) return false;
  }
  return true;
}

// Ours, the SDK's and the Mac wrapper's. Everything else belongs to the system.
bool Ours(std::string_view name) {
  for (const std::string_view prefix : {"NHL_", "REX_", "REXGLUE_", "RINKSIDE_"}) {
    if (Same(name.substr(0, prefix.size()), prefix)) return true;
  }
  return false;
}

std::string TakeAway() {
  std::vector<std::string> names;
#ifdef _WIN32
  if (char* const all = GetEnvironmentStringsA()) {
    for (const char* e = all; *e; e += std::string_view(e).size() + 1) {
      const std::string_view entry(e);
      names.emplace_back(entry.substr(0, entry.find('=', 1)));  // "=C:=C:\..." exists
    }
    FreeEnvironmentStringsA(all);
  }
#else
  for (char** e = environ; e && *e; ++e) {
    const std::string_view entry(*e);
    names.emplace_back(entry.substr(0, entry.find('=')));
  }
#endif
  std::string taken;
  for (const std::string& name : names) {
    if (TakesVariable(name)) continue;
#ifdef _WIN32
    // The C runtime keeps a copy of its own, which the SDK's DLL shares.
    _putenv_s(name.c_str(), "");
    SetEnvironmentVariableA(name.c_str(), nullptr);
#else
    unsetenv(name.c_str());
#endif
    taken += (taken.empty() ? "" : ", ") + name;
  }
  return taken;
}

const std::string g_taken NHL_INIT_FIRST = kRelease ? TakeAway() : std::string();

}  // namespace

bool Release() { return kRelease; }
const char* Line() { return kStamp + std::size(kMark) - 1; }
const std::string& TakenVariables() { return g_taken; }

bool TakesVariable(std::string_view name) {
  if (!kRelease || !Ours(name)) return true;
  for (const std::string_view v : kVariables) {
    if (Same(name, v)) return true;
  }
  return false;
}

bool TakesFlag(std::string_view name) {
  if (!kRelease) return true;
  for (const std::string_view f : kFlags) {
    if (name == f) return true;
  }
  return false;
}

}  // namespace nhl::build_kind
