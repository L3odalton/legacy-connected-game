#include "xbox.h"

#include <chrono>
#include <cstring>
#include <fstream>
#include <functional>
#include <thread>
#include <vector>

#include "child.h"
#include "pages.h"
#include "plat.h"

namespace xbox {
namespace {
// Runs a helper to its end and hands over its lines. False: it did not start, or was stopped.
bool run(const Child::Setup& s, const std::atomic<bool>* cancel, const std::function<void(const std::string&)>& line)
{
    Child c;
    Child::Setup t = s;
    t.talk = true;
    if (!c.start(t)) return false;
    for (int code = 0;;) {
        bool any = false;
        for (std::string l; c.line(l); any = true) line(l);
        if (c.ended(code)) return true;
        if (cancel && *cancel) { c.stop(); return false; }
        if (!any) std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
}

// One step of the installation: the helper's progress lines move frac from `from` on by `share`.
std::string step(const Child::Setup& s, std::atomic<double>& frac, double from, double share, const std::atomic<bool>& cancel,
                 std::string& log, const char* missing)
{
    std::string error, code;
    bool finished = false;
    const bool ran = run(s, &cancel, [&](const std::string& l) {
        if (const std::string d = field_of(l, "done"); !d.empty()) { frac = from + share * atof(d.c_str()); return; }
        log += l + "\n";
        if (!field_of(l, "files").empty()) finished = true;
        error = field_of(l, "error");
        code = field_of(l, "code");
    });
    if (cancel) return "cancelled";
    if (!ran) return missing;
    if (code == "not_the_game") return "This is not NHL Legacy Edition for Xbox 360 (USA, Europe).";
    if (!finished) {
        const bool full = error.find("space") != std::string::npos || error.find("full") != std::string::npos;
        return full ? "The drive is full." : "The game could not be installed. Details are in the logs folder.";
    }
    frac = from + share;
    return "";
}
}  // namespace

bool disc(const fs::path& image)
{
    static constexpr long long kPartitions[] = { 0, 0xFB20, 0x20600, 0x2080000, 0xFD90000, 0x18300000 };
    static constexpr char kMark[] = "MICROSOFT*XBOX*MEDIA";
    std::ifstream f(image, std::ios::binary);
    for (const long long p : kPartitions) {
        char b[sizeof kMark - 1];
        f.clear();
        if (f.seekg(p + 32 * 2048) && f.read(b, sizeof b) && !memcmp(b, kMark, sizeof b)) return true;
    }
    return false;
}

bool installed(const fs::path& dir)
{
    std::error_code ec;
    const fs::path g = game(dir);
    return fs::exists(exe(dir), ec) && fs::exists(g / "default.xex", ec) && fs::is_directory(g / "_compiled", ec) && !fs::exists(g / ".copying", ec);
}

std::string install(const fs::path& dir, const fs::path& image, bool anew, std::atomic<double>& frac, const std::atomic<bool>& cancel, std::string& log)
{
    std::vector<std::string> copy = { "xbox", "-iso", plat::utf8(image), "-game", plat::utf8(game(dir)) };
    if (anew) copy.push_back("-anew");
    const fs::path g = game(dir);
    std::error_code ec;
    fs::create_directories(dir / "logs", ec);
    if (std::string e = step({ .exe = dir / "lcconnect.exe", .args = copy, .dir = dir,
                               .err = dir / "logs" / "install.copy.log" },
                             frac, 0, .45, cancel, log, "lcconnect.exe is missing. Download the launcher again.");
        !e.empty()) return e;
    return step({ .exe = exe(dir), .args = { "--lc_unpack=" + plat::utf8(g) }, .dir = dir / "xbox", .err = dir / "logs" / "install.unpack.log" },
                frac, .45, .55, cancel, log, "nhllegacy.exe is missing. Download the launcher again.");
}

namespace {
using Lines = std::vector<std::pair<std::string, std::string>>;     // key, value; a line without '=' is all key
Lines read_lines(const fs::path& dir)
{
    Lines lines;
    std::ifstream f(dir / "xbox" / "nhl_enhancements.ini");
    for (std::string l; std::getline(f, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        const size_t eq = l.find('=');
        lines.push_back(eq == std::string::npos ? std::pair{ l, std::string("\n") } : std::pair{ l.substr(0, eq), l.substr(eq + 1) });
    }
    return lines;
}
}  // namespace

std::map<std::string, std::string> settings(const fs::path& dir)
{
    std::map<std::string, std::string> out;
    for (const auto& [k, v] : read_lines(dir)) if (v != "\n") out[k] = v;
    return out;
}

void set(const fs::path& dir, const std::vector<std::pair<std::string, std::string>>& values)
{
    Lines lines = read_lines(dir);
    for (const auto& [key, value] : values) {
        bool found = false;
        for (auto& [k, v] : lines) if (k == key && v != "\n") { v = value; found = true; }
        if (!found) lines.push_back({ key, value });
    }
    // Whole or not at all: the game reads the file while it starts.
    const fs::path file = dir / "xbox" / "nhl_enhancements.ini", tmp = dir / "xbox" / "nhl_enhancements.ini.new";
    {
        std::ofstream o(tmp, std::ios::trunc);
        for (const auto& [k, v] : lines) o << k << (v == "\n" ? "" : "=" + v) << "\n";
        if (!o) return;
    }
    std::error_code ec;
    fs::rename(tmp, file, ec);
}

void prepare_settings(const fs::path& dir)
{
    const auto now = settings(dir);
    std::vector<std::pair<std::string, std::string>> v = { { "discord_presence", "0" } };
    for (const auto& [key, value] : { std::pair{ "display_mode", "1" }, std::pair{ "fullscreen", "1" }, std::pair{ "show_fps", "0" }, std::pair{ "show_ping", "0" } })
        if (!now.count(key)) v.push_back({ key, value });
    set(dir, v);
}

std::string season(const fs::path& dir, const fs::path& season, std::ostream& log)
{
    std::string error, files;
    const bool ran = run({ .exe = dir / "lcconnect.exe", .args = { "xbox", "-season", plat::utf8(season), "-game", plat::utf8(game(dir)) }, .dir = dir,
                           .err = dir / "logs" / "season.xbox.log" },
                         nullptr, [&](const std::string& l) {
        if (const std::string e = field_of(l, "error"); !e.empty()) error = e;
        if (const std::string n = field_of(l, "files"); !n.empty()) files = n;
    });
    if (!ran) return "lcconnect.exe did not start";
    if (!error.empty()) return error;
    if (files.empty()) return "lcconnect xbox gave no result";
    log << "season: " << files << " files for the Xbox 360 build\n";
    return "";
}
}  // namespace xbox
