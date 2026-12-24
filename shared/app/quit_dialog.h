// Escape asks "Quit the game?" before the window closes, as the PS3 build does (same words, Cancel
// the default). The dialog runs on its own thread, has no owner and is topmost: the game keeps
// drawing under it, and over a borderless fullscreen window it cannot open behind the game.
#pragma once

#ifdef _WIN32
#include <windows.h>

namespace nhl {

namespace quit_detail {
inline volatile LONG g_asking = 0;
inline volatile DWORD g_thread = 0;

inline BOOL CALLBACK Raise(HWND w, LPARAM) {
  if (!IsWindowVisible(w)) return TRUE;
  SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
  SetForegroundWindow(w);
  return FALSE;
}

inline DWORD WINAPI Ask(LPVOID arg) {
  const HWND game = static_cast<HWND>(arg);
  g_thread = GetCurrentThreadId();
  const bool quit = MessageBoxA(nullptr, "Quit the game?\n\nAny unsaved progress will be lost.", "Confirm exit",
                                MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2 | MB_SETFOREGROUND | MB_TOPMOST) == IDOK;
  g_thread = 0;
  InterlockedExchange(&g_asking, 0);
  if (quit) PostMessageA(game, WM_CLOSE, 0, 0);
  else SetForegroundWindow(game);
  return 0;
}
}  // namespace quit_detail

// A dialog is up: its keys are not the game's.
inline bool QuitAsking() { return quit_detail::g_asking != 0; }

// Called from the game's own thread while its window has the focus. A second request while the
// dialog is up brings it to the front.
inline void RequestQuit() {
  using namespace quit_detail;
  if (InterlockedCompareExchange(&g_asking, 1, 0) != 0) {
    if (const DWORD tid = g_thread) EnumThreadWindows(tid, Raise, 0);
    return;
  }
  const HWND game = GetForegroundWindow();
  AllowSetForegroundWindow(ASFW_ANY);
  if (HANDLE t = CreateThread(nullptr, 64u * 1024, Ask, game, 0, nullptr)) { CloseHandle(t); return; }
  InterlockedExchange(&g_asking, 0);
}

}  // namespace nhl
#else
namespace nhl {
// shared/app/linux/window.cpp
bool QuitAsking();
void RequestQuit();
}  // namespace nhl
#endif
