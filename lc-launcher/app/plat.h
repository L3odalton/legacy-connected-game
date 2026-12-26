// Everything the launcher needs from the operating system beyond SDL and the standard
// library. One plat_<system>.cpp implements it; no other file of the app includes a
// system header.
#pragma once
#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

namespace plat {
namespace fs = std::filesystem;

fs::path exe_path();
std::vector<std::string> arguments();              // UTF-8, without the program itself
fs::path programs_dir();                           // where programs of this user go
std::vector<fs::path> drives();                    // the top of the file list
struct Fonts { fs::path regular, bold; float scale; };   // scale: font size to CSS pixels
Fonts fonts();

// The app's entry in the system: the list of installed apps and the shortcuts. name is what the
// installation is called there.
std::string register_app(const fs::path& dir, const std::string& name, const std::string& version, uint64_t bytes, bool menu, bool desktop);
void registered_version(const fs::path& dir, const std::string& name, const std::string& version);   // after an update
void unregister_app(const fs::path& dir, const std::string& name);   // only what points into dir
fs::path registered_dir(const std::string& name);  // where the app is installed, or empty

// A window without the system's title bar still gets the system's edge: the thin line, the
// round corners and the shadow. native is the system's own handle.
void window_edge(void* native, bool light);

bool recycle(const fs::path& p);                   // a file or folder into the system's bin
void open(const fs::path& folder);                 // in the file manager
void reveal(const fs::path& file);                 // shows it in the file manager
// One launcher per program file: false when it already runs, and that one is told so;
// knocked() is then true there once. raise() brings a program's window to the front.
bool first(const fs::path& exe);
bool knocked();
void raise(int pid);
// The refresh rate of a monitor, counted as the Xbox 360 build's setting counts them: 0 is the
// main one, from 1 on the system's list. 0 when it says none.
int refresh_rate(int monitor);
// SDL says 0 for every program started without a console window; the system knows better.
int exit_code(int pid, int sdl);
bool start(const fs::path& exe, const std::vector<std::string>& args, const fs::path& cwd);

std::string utf8(const fs::path& p);
fs::path from_utf8(const std::string& s);
}  // namespace plat
