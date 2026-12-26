#include "mod_list.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>

#include "ini.h"

namespace fs = std::filesystem;

std::string narrow(const std::wstring& w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring widen(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

fs::path mods_dir(const std::wstring& install_dir) { return fs::path(install_dir) / "xbox" / "game" / "mods"; }

fs::path mod_content(const fs::path& mod)
{
    std::error_code ec;
    return fs::is_directory(mod / "files", ec) ? mod / "files" : mod;
}

bool folder_junk(const fs::path& p)
{
    const std::wstring n = p.filename().wstring();
    for (const wchar_t* j : { L"desktop.ini", L"Thumbs.db", L".DS_Store" }) if (_wcsicmp(n.c_str(), j) == 0) return true;
    return n.rfind(L"._", 0) == 0;
}

namespace {
// The roster is not one of the game files. Without files\ the files at the top of the folder are the
// mod's own (mod.json, patches, readme).
void count_files(const fs::path& mod, ModInfo& m)
{
    std::error_code ec;
    const fs::path content = mod_content(mod);
    for (auto f = fs::recursive_directory_iterator(mod, ec); f != fs::recursive_directory_iterator(); f.increment(ec)) {
        if (!f->is_regular_file(ec) || folder_junk(f->path())) continue;
        const fs::path rel = f->path().lexically_relative(content);
        const bool game = !rel.empty() && *rel.begin() != ".." && (content != mod || rel.has_parent_path());
        if (game && _wcsicmp(rel.generic_wstring().c_str(), L"db/nhlng.db") != 0) m.game_files++;
    }
    m.roster = fs::is_regular_file(content / "db" / "nhlng.db", ec);
}
}  // namespace

std::vector<ModInfo> list_mods(const std::wstring& install_dir)
{
    Ini ini;
    ini.load((fs::path(install_dir) / "nhl_settings.ini").wstring());
    std::vector<ModInfo> out;
    std::error_code ec;
    for (auto it = fs::directory_iterator(mods_dir(install_dir), ec); it != fs::directory_iterator(); it.increment(ec)) {
        const std::wstring folder = it->path().filename().wstring();
        // Not mods for the game either; .incoming is an install in progress.
        if (!it->is_directory(ec) || folder.rfind(L".", 0) == 0 || folder.rfind(L"_", 0) == 0) continue;
        ModInfo m;
        m.name = narrow(folder);
        m.enabled = ini.get("mods", m.name, "1") != "0";
        count_files(it->path(), m);
        out.push_back(std::move(m));
    }
    // Load order: [launcher] mod_order first, then the rest alphabetically.
    std::vector<std::string> order;
    const std::string list = ini.get("launcher", "mod_order");
    for (size_t a = 0; a < list.size();) {
        size_t b = list.find('|', a);
        if (b == std::string::npos) b = list.size();
        if (b > a) order.push_back(list.substr(a, b - a));
        a = b + 1;
    }
    auto rank = [&](const std::string& n) {
        for (size_t i = 0; i < order.size(); i++)
            if (_stricmp(order[i].c_str(), n.c_str()) == 0) return i;
        return order.size();
    };
    std::sort(out.begin(), out.end(), [&](const ModInfo& a, const ModInfo& b) {
        const size_t ra = rank(a.name), rb = rank(b.name);
        return ra != rb ? ra < rb : _stricmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return out;
}

void set_mod_order(const std::wstring& install_dir, const std::vector<std::string>& names)
{
    const fs::path ini_path = fs::path(install_dir) / "nhl_settings.ini";
    Ini ini;
    if (!ini.load(ini_path.wstring()) && fs::exists(ini_path)) return;   // never overwrite what could not be read
    std::string list;
    for (const std::string& n : names) list += (list.empty() ? "" : "|") + n;
    ini.set("launcher", "mod_order", list);
    ini.save(ini_path.wstring(), kIniHead);
}

void set_mod_enabled(const std::wstring& install_dir, const std::string& name, bool on)
{
    const fs::path ini_path = fs::path(install_dir) / "nhl_settings.ini";
    Ini ini;
    ini.load(ini_path.wstring());
    ini.set("mods", name, on ? "1" : "0");
    ini.save(ini_path.wstring(), kIniHead);
}

std::string active_roster(const std::wstring& install_dir)
{
    Ini ini;
    ini.load((fs::path(install_dir) / "nhl_settings.ini").wstring());
    return ini.get("launcher", "roster");
}

bool has_server_roster(const std::wstring& install_dir)
{
    std::error_code ec;
    return fs::is_regular_file(fs::path(install_dir) / "xbox" / "parts" / "season" / "db" / "nhlng.db", ec);
}

void set_active_roster(const std::wstring& install_dir, const std::string& mod)
{
    const fs::path ini_path = fs::path(install_dir) / "nhl_settings.ini";
    Ini ini;
    if (!ini.load(ini_path.wstring()) && fs::exists(ini_path)) return;   // never overwrite what could not be read
    ini.set("launcher", "roster", mod);
    ini.save(ini_path.wstring(), kIniHead);
}

int season_file_year(const fs::path& season_txt)
{
    FILE* f = _wfopen(season_txt.c_str(), L"rb");
    if (!f) return 0;
    char line[256];
    int year = 0;
    while (!year && fgets(line, sizeof line, f)) sscanf(line, " year = %d", &year);
    fclose(f);
    return year;
}
