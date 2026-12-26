#include "xbox.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <functional>
#include <thread>
#include <vector>

#include "../ini.h"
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

// Tries again for a moment: the game or a virus scanner holds the file.
bool retry(const std::function<bool()>& once)
{
    for (int left = 10; !once(); std::this_thread::sleep_for(std::chrono::milliseconds(5))) if (--left == 0) return false;
    return true;
}

// True without a file. False: it is there and cannot be read.
bool read_once(const fs::path& file, Lines& lines)
{
    lines.clear();
    std::ifstream f(file);
    if (!f) {
        std::error_code ec;
        return fs::status(file, ec).type() == fs::file_type::not_found;
    }
    for (std::string l; std::getline(f, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        const size_t eq = l.find('=');
        lines.push_back(eq == std::string::npos ? std::pair{ l, std::string("\n") } : std::pair{ l.substr(0, eq), l.substr(eq + 1) });
    }
    return !f.bad();
}

bool read_lines(const fs::path& dir, Lines& lines)
{
    return retry([&] { return read_once(dir / "xbox" / "nhl_enhancements.ini", lines); });
}
}  // namespace

std::map<std::string, std::string> settings(const fs::path& dir)
{
    std::map<std::string, std::string> out;
    Lines lines;
    read_lines(dir, lines);
    for (const auto& [k, v] : lines) if (v != "\n") out[k] = v;
    return out;
}

void set(const fs::path& dir, const std::vector<std::pair<std::string, std::string>>& values)
{
    Lines lines;
    if (!read_lines(dir, lines)) return;        // it would look empty, and every other key would be gone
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
        o.close();
        if (!o) return;
    }
    std::error_code ec;
    if (!retry([&] { fs::rename(tmp, file, ec); return !ec; })) fs::remove(tmp, ec);
}

std::string music_gain(const fs::path& dir)
{
    const auto now = settings(dir);
    if (const auto it = now.find("usermusic_gain"); it != now.end() && !it->second.empty()) return it->second;
    Ini ini;
    ini.load((dir / "nhl_settings.ini").wstring());
    return ini.get("game", "usermusic_gain", "12");
}

void prepare_settings(const fs::path& dir)
{
    const auto now = settings(dir);
    std::vector<std::pair<std::string, std::string>> v = { { "discord_presence", "0" } };
    for (const auto& [key, value] : { std::pair{ "display_mode", "1" }, std::pair{ "fullscreen", "1" }, std::pair{ "show_fps", "0" }, std::pair{ "show_ping", "0" } })
        if (!now.count(key)) v.push_back({ key, value });
    set(dir, v);
}

namespace {
// Text of a small file, "" without it.
std::string text_of(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

// A folder whose files go over the game.
struct Layer {
    fs::path root;
    const char* only = "";      // of a mod: this folder in it
    const char* without = "";   // all but this one
};

std::vector<fs::path> files_of(const Layer& l)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(l.root / l.only, ec), end; !ec && it != end; it.increment(ec))
        if (*l.without && it.depth() == 0 && it->path().filename() == l.without) it.disable_recursion_pending();
        else if (it->is_regular_file(ec) && it->path() != l.root / "season.id") out.push_back(it->path());
    return out;
}

constexpr const char* kMods[][2] = { { "goal_horns", "Goal songs" }, { "scoreboard", "Scorebug" } };

bool part_here(const fs::path& dir, const std::string& id)
{
    std::error_code ec;
    return fs::is_regular_file(parts(dir) / id / "season.id", ec);
}

int part_year(const fs::path& dir) { return season_file_year(parts(dir) / "season" / "season" / "season.txt"); }

Ini read_ini(const fs::path& dir)
{
    Ini ini;
    ini.load((dir / "nhl_settings.ini").wstring());
    return ini;
}

void change_ini(const fs::path& dir, const std::vector<std::array<std::string, 3>>& values)
{
    const std::wstring f = (dir / "nhl_settings.ini").wstring();
    Ini ini;
    std::error_code ec;
    if (!ini.load(f) && fs::exists(f, ec)) return;      // never over what could not be read
    bool other = false;
    for (const auto& [section, key, value] : values) {
        if (ini.get(section, key, "\n") == value) continue;
        ini.set(section, key, value);
        other = true;
    }
    if (other) ini.save(f, kIniHead);
}

// The season's goal songs were a part of their own up to 1.0.9; now that part is a mod. False: not all of it could be moved.
bool join_songs(const fs::path& dir)
{
    std::error_code ec;
    const fs::path old = parts(dir) / "goal_horns", to = parts(dir) / "season" / "goal_horns";
    if (!part_here(dir, "goal_horns") || !has_server_roster(dir.wstring())) return true;
    fs::create_directories(to, ec);
    for (const fs::path& f : files_of({ old, "goal_horns" })) {
        fs::rename(f, to / f.filename(), ec);
        if (ec) return false;
    }
    fs::remove_all(old, ec);
    if (ec) return false;
    fs::remove(parts(dir) / "goal_horns.look", ec);
    return true;
}
}  // namespace

std::map<std::string, std::string> server_titles(const fs::path& dir)
{
    std::map<std::string, std::string> out;
    std::istringstream in(text_of(parts(dir) / "server.txt"));
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        const size_t tab = l.find('\t');
        if (!l.empty()) out[l.substr(0, tab)] = tab == std::string::npos ? "" : l.substr(tab + 1);
    }
    return out;
}

void keep_titles(const fs::path& dir)
{
    std::vector<std::array<std::string, 3>> v;
    for (const auto& [id, title] : server_titles(dir)) if (!title.empty() && part_here(dir, id)) v.push_back({ "parts", id + "_title", title });
    change_ini(dir, v);
}

std::string season_title(const fs::path& dir)
{
    if (!has_server_roster(dir.wstring())) return "";
    if (const std::string t = read_ini(dir).get("parts", "season_title"); !t.empty()) return t;
    const int year = part_year(dir);
    return year ? season_name(year) : "Season";
}

std::string season_holds(const fs::path& dir)
{
    std::error_code ec;
    const fs::path at = parts(dir) / "season";
    bool cap = false, icing = false;
    std::istringstream in(text_of(at / "season" / "season.txt"));
    for (std::string l; std::getline(in, l);) {
        std::istringstream words(l);
        std::string name, is, value;
        if (!(words >> name >> is >> value) || is != "=") continue;
        cap |= name == "cap";
        icing |= name == "rule" && value == "hybrid_icing";
    }
    std::string out;
    const std::pair<bool, const char*> all[] = { { fs::exists(at / "db", ec), "Teams" }, { fs::exists(at / "fe" / "ion", ec), "Pictures" },
                                                 { fs::exists(at / "goal_horns", ec), "Goal songs" }, { cap, "Salary cap" }, { icing, "Hybrid icing" } };
    for (const auto& [there, name] : all) if (there) out += (out.empty() ? "" : ", ") + std::string(name);
    return out;
}

std::vector<Part> part_mods(const fs::path& dir)
{
    const Ini ini = read_ini(dir);
    std::vector<Part> out;
    for (const auto& [id, name] : kMods) {
        if (!part_here(dir, id)) continue;
        const std::string title = ini.get("parts", id + std::string("_title"));
        out.push_back({ id, title.empty() ? name : title, ini.get("parts", id, "1") != "0" });      // one that is new is on
    }
    return out;
}

void set_part(const fs::path& dir, const std::string& id, bool on) { change_ini(dir, { { "parts", id, on ? "1" : "0" } }); }

void settle(const fs::path& dir)
{
    std::error_code ec;
    // Before there were parts the whole content was one folder; what is in it need not be loaded again.
    if (fs::exists(dir / "xbox" / "season", ec) && !fs::exists(parts(dir), ec)) {
        fs::create_directories(parts(dir), ec);
        fs::rename(dir / "xbox" / "season", parts(dir) / "season", ec);
    }
    const Ini ini = read_ini(dir);
    const bool there = has_server_roster(dir.wstring()), moved = ini.get("parts", "layout") == "2";
    if (!moved && !join_songs(dir)) return;
    std::vector<std::array<std::string, 3>> v = { { "parts", "layout", "2" } };
    if (there) {
        const int year = part_year(dir);
        const std::string season = year ? std::to_string(year) : season_title(dir);
        // One that an earlier launcher loaded is not new: a choice the player made there stays.
        const std::string known = ini.get("parts", "seasons");
        const bool had = ("," + known + ",").find("," + season + ",") != std::string::npos;
        if (!had && (moved || ini.get("launcher", "roster", "\n") == "\n")) v.push_back({ "launcher", "roster", kServerRoster });
        if (!had) v.push_back({ "parts", "seasons", known.empty() ? season : known + "," + season });
    }
    change_ini(dir, v);
}

bool icon_passing_allowed(const fs::path& dir) { return server_titles(dir).count("icon_passing") != 0; }

std::vector<std::string> parts_on(const fs::path& dir, bool online)
{
    std::vector<std::string> out;
    if (online) {
        const auto on = server_titles(dir);
        for (const char* p : { "season", "goal_horns", "scoreboard" }) if (on.count(p)) out.push_back(p);
        return out;
    }
    if (active_roster(dir.wstring()) == kServerRoster && has_server_roster(dir.wstring())) out.push_back("season");
    for (const Part& p : part_mods(dir)) if (p.on) out.push_back(p.id);
    return out;
}

std::string prepare(const fs::path& dir, bool online, std::ostream& log)
{
    settle(dir);
    std::error_code ec;
    const fs::path mods = game(dir) / "_mods", list = mods / "lc-files.txt";
    const std::string roster = online ? std::string(kServerRoster) : active_roster(dir.wstring());
    // The mods that are on, the last one wins a file. Online none is: the game plays online only
    // without mods. Of the mods that bring a roster only the chosen one.
    std::vector<std::string> on;
    if (!online)
        for (const ModInfo& m : list_mods(dir.wstring()))
            if (m.enabled && (!m.roster || m.name == roster)) on.insert(on.begin(), m.name);

    const std::vector<std::string> played = parts_on(dir, online);
    const bool songs = std::find(played.begin(), played.end(), "goal_horns") != played.end();
    std::string key = "3";
    std::vector<Layer> from;
    for (const std::string& p : played) {
        // The mod's goal songs are played instead of the season's, not between them.
        from.push_back({ parts(dir) / p, "", songs && p == "season" ? "goal_horns" : "" });
        key += "|" + p + "=" + text_of(parts(dir) / p / "season.id");
    }
    // The game takes a mod's files from its own folder, but these two only from here.
    for (const std::string& n : on)
        for (const char* d : { "season", "goal_horns" }) {
            const Layer l = { xbox_mod_content(game(dir) / "mods" / fs::u8path(n)), d };
            for (const fs::path& f : files_of(l))
                key += "|" + plat::utf8(f) + "=" + std::to_string(fs::file_size(f, ec)) + "," + std::to_string(fs::last_write_time(f, ec).time_since_epoch().count());
            from.push_back(l);
        }
    from.push_back({ dir / "xbox" / "trax" });
    key += "|" + text_of(dir / "data" / "trax_cache" / "built.txt");
    key = std::to_string(std::hash<std::string>{}(key));

    std::vector<std::string> laid;
    {
        std::istringstream in(text_of(list));
        std::string have, line;
        std::getline(in, have);
        while (std::getline(in, line)) if (!line.empty()) laid.push_back(line);
        if (have != key || laid.empty()) {
            for (const std::string& rel : laid) {
                const fs::path f = mods / fs::u8path(rel);
                if (!retry([&] { fs::remove(f, ec); return !ec; })) return "cannot remove " + plat::utf8(f);
                for (fs::path d = f.parent_path(); d != mods && fs::remove(d, ec);) d = d.parent_path();    // empty folders
            }
            std::map<std::string, fs::path> files;      // by its place; the last layer wins
            for (const Layer& l : from)
                for (const fs::path& f : files_of(l)) files[plat::utf8(f.lexically_relative(l.root))] = f;
            laid.clear();
            for (const auto& [rel, f] : files) laid.push_back(rel);
            fs::create_directories(mods, ec);
            auto note = [&](const std::string& first) {
                std::ofstream out(list, std::ios::binary | std::ios::trunc);
                out << first << "\n";
                for (const std::string& rel : laid) out << rel << "\n";
                out.close();
                return !out.fail();
            };
            // Listed before they are there: one that is broken off leaves nothing behind.
            if (!note("unfinished")) return "cannot write " + plat::utf8(list);
            for (const auto& [rel, f] : files) {
                const fs::path to = mods / fs::u8path(rel);
                fs::create_directories(to.parent_path(), ec);
                fs::remove(to, ec);
                fs::create_hard_link(f, to, ec);       // the same drive: no second copy
                if (ec) fs::copy_file(f, to, fs::copy_options::overwrite_existing, ec);
                if (ec) return "cannot write " + plat::utf8(to);
            }
            if (!note(key)) return "cannot write " + plat::utf8(list);
        }
    }
    fs::create_directories(game(dir) / "mods", ec);
    {
        std::ofstream out(game(dir) / "mods" / "enabled.txt", std::ios::binary | std::ios::trunc);
        out << "# written by the launcher\n";
        for (const std::string& n : on) out << n << "\n";
        if (!out) return "cannot write the list of mods";
    }
    log << (online ? "online: " : "offline: ");
    for (const std::string& p : played) log << p << ", ";
    log << laid.size() << " files over the game, " << on.size() << " mods\n";
    return "";
}
}  // namespace xbox
