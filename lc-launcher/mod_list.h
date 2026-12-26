// The player's mods and the roster of offline games: the folders in <install>\xbox\game\mods and what
// nhl_settings.ini says about them.
#pragma once
#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

std::string narrow(const std::wstring& w);
std::wstring widen(const std::string& s);

std::filesystem::path mods_dir(const std::wstring& install_dir);
// A mod's game files are in <mod>\files if it has one, else in the folders of <mod>; its roster is
// db\nhlng.db there.
std::filesystem::path mod_content(const std::filesystem::path& mod);
// Files of Explorer and macOS, not the mod's.
bool folder_junk(const std::filesystem::path& p);

struct ModInfo {
    std::string name;      // folder name under mods_dir (UTF-8)
    int game_files = 0;    // without its roster
    bool enabled = true;
    bool roster = false;
};
// Mods in mods_dir with their on/off state from nhl_settings.ini [mods], in
// load order: [launcher] mod_order = names joined by '|' (no file name can hold one),
// then mods not in that list, alphabetically. Higher in the order (earlier) wins.
std::vector<ModInfo> list_mods(const std::wstring& install_dir);
void set_mod_enabled(const std::wstring& install_dir, const std::string& name, bool on);
void set_mod_order(const std::wstring& install_dir, const std::vector<std::string>& names);
// Installs mods from a drop (mod_import.cpp): a folder or an archive that is a mod, or holds several one
// level down. The source is only read. A mod of the same name is replaced and keeps its place and on/off
// state; new mods are on, at the top of the load order. Blocking; frac gets 0..1, cancel stops it. "" or
// an error; summary says what was installed, names the mods it became, the main one last.
std::string import_mod(const std::wstring& install_dir, const std::wstring& src, std::atomic<double>* frac,
                       const std::atomic<bool>* cancel, std::string* summary, std::vector<std::string>* names = nullptr);

// The roster of offline games, [launcher] roster: a mod's name, kServerRoster for the server's season
// that is here, or "" for the original game.
constexpr const char* kServerRoster = ":server";    // no mod's folder can have that name
std::string active_roster(const std::wstring& install_dir);
void set_active_roster(const std::wstring& install_dir, const std::string& mod);
bool has_server_roster(const std::wstring& install_dir);
int season_file_year(const std::filesystem::path& season_txt);     // its line "year = 2026", 0: none
