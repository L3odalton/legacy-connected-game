// The game's window and desktop, for what the Windows code does with an HWND.
#pragma once

namespace rex::ui {
class Window;
}

namespace nhl::app {

// UI thread: the window's inner size, in logical pixels.
void ResizeWindow(rex::ui::Window* window, int width, int height);

// Whether the desktop asks for dark apps; read once.
bool SystemPrefersDark();

}  // namespace nhl::app
