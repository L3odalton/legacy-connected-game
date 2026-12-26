// Bug-report zip (see bug_report.h). Layout inside the zip:
//   report.txt                  the player's note, date, PC (CPU, GPU, Windows), enabled mods, exe info
//   note.txt, version.txt       the note and the program's version alone, for the server
//   nhl_settings.ini
//   nhl_enhancements.ini        the game's own settings
//   logs\                       the last two sessions (the newest is the one that went wrong), the
//                               game's own logs and its crash reports
#include "bug_report.h"

#include <windows.h>
#include <dxgi.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "mod_list.h"
#include "miniz.h"

namespace fs = std::filesystem;

namespace {

constexpr int kLogSessions = 2;      // newest session + the one before it

constexpr const char* kUnknown = "?";    // online, but the log does not say where

// The server a game was played on, "" offline. log: its .err.log.
std::string server_of_game(const fs::path& log)
{
    std::wstring n = log.wstring();
    std::ifstream f(fs::path(n.substr(0, n.size() - 8) + L".launcher.log"));
    std::string at;
    for (std::string l; std::getline(f, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.rfind("server: ", 0) == 0) return l.substr(8);
        if (l.rfind("online: ", 0) == 0) at = kUnknown;
    }
    return at;
}

// nhl_settings.ini without the servers the player uses and the places of their own files.
std::string settings_for_server(const fs::path& ini)
{
    std::ifstream f(ini, std::ios::binary);
    std::string out;
    bool in = false;
    for (std::string l; std::getline(f, l);) {
        if (!l.empty() && l[0] == '[') in = _strnicmp(l.c_str(), "[online]", 8) == 0;
        if (l.rfind("game_source", 0) == 0) continue;
        if (!in || l[0] == '[') out += l + "\n";
    }
    return out;
}

ULONGLONG file_time(const fs::path& p, bool creation)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) return 0;
    const FILETIME& t = creation ? a.ftCreationTime : a.ftLastWriteTime;
    return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime;
}

std::string reg_string(HKEY root, const wchar_t* key, const wchar_t* value)
{
    wchar_t buf[256];
    DWORD n = sizeof buf;
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &n) != ERROR_SUCCESS) return "?";
    return narrow(buf);
}

std::string gpu_names()
{
    std::string out;
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) return "?";
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            char line[320], driver[48] = "";
            LARGE_INTEGER v;
            if (SUCCEEDED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v)))
                snprintf(driver, sizeof driver, ", driver %u.%u.%u.%u", HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart));
            snprintf(line, sizeof line, "%s%s (%llu MB%s)", out.empty() ? "" : "; ", narrow(d.Description).c_str(),
                     (unsigned long long)(d.DedicatedVideoMemory >> 20), driver);
            out += line;
        }
        a->Release();
    }
    f->Release();
    return out.empty() ? "?" : out;
}

std::string windows_version()
{
    std::string name = reg_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName");
    const std::string build = reg_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuild");
    // Windows 11 still says "Windows 10" in ProductName; build 22000+ is 11
    if (atoi(build.c_str()) >= 22000 && name.rfind("Windows 10", 0) == 0) name.replace(8, 2, "11");
    return name + " (build " + build + ")";
}

// "release 93be8cdd", by the text it has in it (rinkside, shared/app/build_kind.cpp).
std::string build_kind(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    const std::string all(std::istreambuf_iterator<char>(f), {}), mark = "NHL_BUILD_KIND=";
    const size_t at = all.find(mark);
    if (at == std::string::npos) return "dev, without a mark";
    const size_t from = at + mark.size();
    return all.substr(from, std::min<size_t>(all.find('\0', from) - from, 40));
}

std::string exe_info(const fs::path& p)
{
    std::error_code ec;
    if (!fs::exists(p, ec)) return "missing";
    SYSTEMTIME st;
    const ULONGLONG t = file_time(p, false);
    FILETIME ft = { (DWORD)t, (DWORD)(t >> 32) }, lt;
    FileTimeToLocalFileTime(&ft, &lt);
    FileTimeToSystemTime(&lt, &st);
    char b[96];
    snprintf(b, sizeof b, "%llu bytes, built %04u-%02u-%02u %02u:%02u", (unsigned long long)fs::file_size(p, ec),
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return b;
}

struct Zip {
    mz_zip_archive z = {};
    FILE* f = nullptr;
    std::string err;

    bool open(const fs::path& p)
    {
        f = _wfopen(p.c_str(), L"wb");
        if (!f) { err = "cannot create " + narrow(p.wstring()); return false; }
        if (!mz_zip_writer_init_cfile(&z, f, MZ_ZIP_FLAG_WRITE_ZIP64)) { err = "zip init failed"; return false; }
        return true;
    }
    void add_text(const std::string& name, const std::string& s, mz_uint level = MZ_DEFAULT_LEVEL)
    {
        if (err.empty() && !mz_zip_writer_add_mem(&z, name.c_str(), s.data(), s.size(), level)) err = "zip: cannot add " + name;
    }
    // Missing or locked files are skipped, not fatal: a report with what could be read beats none.
    void add_file(const std::string& name, const fs::path& src, mz_uint level)
    {
        if (!err.empty()) return;
        FILE* in = _wfopen(src.c_str(), L"rb");
        if (!in) return;
        _fseeki64(in, 0, SEEK_END);
        const long long n = _ftelli64(in);
        _fseeki64(in, 0, SEEK_SET);
        if (n > 0 && !mz_zip_writer_add_cfile(&z, name.c_str(), in, (mz_uint64)n, nullptr, nullptr, 0, level, nullptr, 0, nullptr, 0))
            err = "zip: cannot add " + name;
        fclose(in);
    }
    bool close()
    {
        const bool ok = err.empty() && mz_zip_writer_finalize_archive(&z);
        mz_zip_writer_end(&z);
        if (f) fclose(f);
        f = nullptr;
        if (!ok && err.empty()) err = "zip finalize failed";
        return ok;
    }
};

// The games' logs, newest first.
std::vector<std::pair<ULONGLONG, fs::path>> game_logs(const fs::path& logs)
{
    std::vector<std::pair<ULONGLONG, fs::path>> sessions;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(logs, ec)) {
        const std::wstring n = e.path().filename().wstring();
        if (n.rfind(L"game_", 0) == 0 && n.size() > 8 && n.substr(n.size() - 8) == L".err.log")
            sessions.push_back({ file_time(e.path(), true), e.path() });
    }
    std::sort(sessions.begin(), sessions.end(), [](auto& a, auto& b) { return a.first > b.first; });
    return sessions;
}

}  // namespace

std::string last_game_server(const std::wstring& install_dir)
{
    const auto all = game_logs(fs::path(install_dir) / "logs");
    const std::string s = all.empty() ? "" : server_of_game(all[0].second);
    return s == kUnknown ? "" : s;
}

std::string make_bug_report(const std::wstring& install_dir, const std::string& note, std::wstring* zip_out, const std::string& server)
{
    const fs::path install = install_dir, logs = install / "logs", game = install / "xbox";
    std::error_code ec;
    fs::create_directories(logs, ec);

    const auto all = game_logs(logs);
    std::vector<std::pair<ULONGLONG, fs::path>> sessions;
    const bool offline = !all.empty() && server_of_game(all[0].second).empty();
    for (const auto& s : all) {
        const std::string at = server.empty() ? "" : server_of_game(s.second);
        if (server.empty() || at == server || (at.empty() && offline)) sessions.push_back(s);
        if (sessions.size() == kLogSessions) break;
    }
    if (sessions.empty() && note.empty()) return "No game logs yet. Play once, then create the report.";

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t stamp[40];
    swprintf(stamp, 40, L"bug_report_%04u%02u%02u_%02u%02u%02u.zip", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    const fs::path zip_path = logs / stamp;

    Zip zip;
    if (!zip.open(zip_path)) return zip.err;

    // report.txt
    {
        std::string r = "NHL Legacy native port, bug report\n";
        char b[64];
        snprintf(b, sizeof b, "%04u-%02u-%02u %02u:%02u\n\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
        r += b;
        r += "What happened (player's words):\n" + (note.empty() ? std::string("(nothing written)") : note) + "\n\n";
        if (!sessions.empty()) r += "Session: " + narrow(sessions[0].second.filename().wstring()) + "\n";
        r += "CPU: " + reg_string(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString") + "\n";
        r += "GPU: " + gpu_names() + "\n";
        r += "Windows: " + windows_version() + "\n";
        MEMORYSTATUSEX ms = { sizeof ms };
        if (GlobalMemoryStatusEx(&ms)) { snprintf(b, sizeof b, "RAM: %llu MB\n", (unsigned long long)(ms.ullTotalPhys >> 20)); r += b; }
        r += "nhllegacy.exe: " + exe_info(game / "nhllegacy.exe") + ", " + build_kind(game / "nhllegacy.exe") + "\n";
        r += "Mods:";
        int nm = 0;
        for (const ModInfo& m : list_mods(install_dir))
            if (m.enabled) { r += (nm++ ? ", " : " ") + m.name; }
        r += nm ? "\n" : " none\n";
        zip.add_text("report.txt", r);
    }
    zip.add_text("note.txt", note);
    zip.add_file("version.txt", install / "version.txt", MZ_DEFAULT_LEVEL);
    if (server.empty()) zip.add_file("nhl_settings.ini", install / "nhl_settings.ini", MZ_DEFAULT_LEVEL);
    else zip.add_text("nhl_settings.ini", settings_for_server(install / "nhl_settings.ini"));

    for (int i = 0; i < (int)sessions.size(); i++) {
        const fs::path err = sessions[i].second;
        std::wstring base = err.filename().wstring();
        base = base.substr(0, base.size() - 8);   // drop ".err.log"
        zip.add_file("logs/" + narrow(base) + ".err.log", err, MZ_DEFAULT_LEVEL);
        for (const wchar_t* part : { L".out.log", L".launcher.log", L".lcconnect.log" })
            zip.add_file("logs/" + narrow(base + part), logs / (base + part), MZ_DEFAULT_LEVEL);
    }

    zip.add_file("nhl_enhancements.ini", game / "nhl_enhancements.ini", MZ_DEFAULT_LEVEL);
    std::vector<std::pair<ULONGLONG, fs::path>> own[2];     // the game's logs, its crash reports
    for (const auto& e : fs::directory_iterator(game / "logs", ec)) {
        const std::wstring n = e.path().filename().wstring();
        if (n.rfind(L"nhllegacy_", 0) == 0) own[0].push_back({ file_time(e.path(), false), e.path() });
        else if (n.rfind(L"crash_", 0) == 0) own[1].push_back({ file_time(e.path(), false), e.path() });
    }
    for (auto& list : own) {
        std::sort(list.begin(), list.end(), [](auto& a, auto& b) { return a.first > b.first; });
        for (int i = 0; i < (int)list.size() && i < kLogSessions; i++)
            zip.add_file("logs/" + narrow(list[i].second.filename().wstring()), list[i].second, MZ_DEFAULT_LEVEL);
    }

    if (!zip.close()) {
        fs::remove(zip_path, ec);
        return zip.err;
    }
    if (zip_out) *zip_out = zip_path.wstring();
    return "";
}
