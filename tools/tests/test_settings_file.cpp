// The writer of nhl_enhancements.ini (shared/renderer/core/nhl_settings.h): two threads saving at
// once lose nothing, a file that cannot be read is left alone. Built and run by
// test_settings_file.ps1, which stubs rex/filesystem.h with the folder of the test.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>

#include "shared/renderer/core/nhl_settings.h"

namespace {
int g_failed = 0;

void Check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  g_failed += !ok;
}

std::string Text() {
  std::ifstream f(nhl::SettingsPath(), std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}

// The file held by someone else, with what they still allow.
HANDLE Hold(DWORD share) {
  return CreateFileW(nhl::SettingsPath().c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, 0, nullptr);
}
}  // namespace

int main() {
  Check(nhl::SaveSettings({{"kept", "yes"}}) && nhl::LoadSettings().size() == 1, "a new file");

  constexpr int kSaves = 150;
  const auto save = [](const char* prefix) {
    for (int i = 0; i < kSaves; ++i) nhl::SaveSetting(prefix + std::to_string(i), std::to_string(i));
  };
  std::thread a(save, "a"), b(save, "b");
  a.join();
  b.join();
  const auto all = nhl::LoadSettings();
  bool whole = all.size() == 2 * kSaves + 1 && all.at("kept") == "yes";
  for (int i = 0; whole && i < kSaves; ++i)
    for (const char* prefix : {"a", "b"}) {
      const auto it = all.find(prefix + std::to_string(i));
      whole = whole && it != all.end() && it->second == std::to_string(i);
    }
  Check(whole, "two threads saving at once lose no key");

  const std::string before = Text();
  HANDLE held = Hold(0);
  Check(held != INVALID_HANDLE_VALUE && !nhl::SaveSettings({{"new", "1"}}), "a file that cannot be read is not saved over");
  CloseHandle(held);
  Check(Text() == before, "and is as it was");

  held = Hold(FILE_SHARE_READ | FILE_SHARE_WRITE);  // can be read, but not replaced
  Check(held != INVALID_HANDLE_VALUE && !nhl::SaveSettings({{"new", "1"}}), "a file that cannot be replaced: not saved");
  CloseHandle(held);
  Check(Text() == before, "and is as it was");

  held = Hold(0);
  std::thread release([held] {
    Sleep(15);
    CloseHandle(held);
  });
  Check(nhl::SaveSettings({{"new", "1"}}) && nhl::LoadSettings().size() == all.size() + 1, "a file held for a moment is saved");
  release.join();

  size_t files = 0;
  for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator(nhl::SettingsPath().parent_path())) ++files;
  Check(files == 1, "no temporary file is left");
  return g_failed != 0;
}
