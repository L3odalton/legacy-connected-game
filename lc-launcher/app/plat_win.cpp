// The Windows side of plat.h.
#include "plat.h"

#include <windows.h>
#include <dwmapi.h>
#include <knownfolders.h>
#include <map>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <mmdeviceapi.h>
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>

#include <fstream>

namespace plat {
namespace {
constexpr const char* kOldName = "NHL Legacy";      // what every installation was called before the builds had names
std::wstring key(const std::string& name) { return L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" + from_utf8(name).wstring(); }

fs::path known(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}

// COM on this thread for as long as a shortcut is read or written.
struct Com {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~Com() { if (SUCCEEDED(hr)) CoUninitialize(); }
};
template <class T> struct Ref {
    T* p = nullptr;
    ~Ref() { if (p) p->Release(); }
    T* operator->() const { return p; }
};

bool write_link(const fs::path& at, const fs::path& exe)
{
    Com com;
    Ref<IShellLinkW> l;
    Ref<IPersistFile> f;
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l.p))) &&
           SUCCEEDED(l->SetPath(exe.c_str())) && SUCCEEDED(l->SetWorkingDirectory(exe.parent_path().c_str())) &&
           SUCCEEDED(l->QueryInterface(IID_PPV_ARGS(&f.p))) && SUCCEEDED(f->Save(at.c_str(), TRUE));
}

fs::path link_target(const fs::path& at)
{
    Com com;
    Ref<IShellLinkW> l;
    Ref<IPersistFile> f;
    wchar_t buf[MAX_PATH] = {};
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l.p))) &&
        SUCCEEDED(l->QueryInterface(IID_PPV_ARGS(&f.p))) && SUCCEEDED(f->Load(at.c_str(), STGM_READ)))
        l->GetPath(buf, MAX_PATH, nullptr, SLGP_RAWPATH);
    return buf;
}

bool same_dir(const fs::path& a, const fs::path& b)
{
    return _wcsicmp(a.lexically_normal().c_str(), b.lexically_normal().c_str()) == 0;
}

// Sets or removes one shortcut. One that points elsewhere belongs to somebody else.
bool shortcut(REFKNOWNFOLDERID where, const std::string& name, const fs::path& exe, bool on)
{
    const fs::path at = known(where) / from_utf8(name + ".lnk");
    std::error_code ec;
    if (on) return write_link(at, exe);
    if (fs::exists(at, ec) && same_dir(link_target(at).parent_path(), exe.parent_path())) fs::remove(at, ec);
    return true;
}

bool has_shortcut(REFKNOWNFOLDERID where, const std::string& name, const fs::path& exe)
{
    const fs::path at = known(where) / from_utf8(name + ".lnk");
    std::error_code ec;
    return fs::exists(at, ec) && same_dir(link_target(at).parent_path(), exe.parent_path());
}

struct Http {
    HINTERNET h = nullptr;
    ~Http() { if (h) WinHttpCloseHandle(h); }
};
}  // namespace

std::string utf8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }
fs::path from_utf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

fs::path exe_path()
{
    std::wstring b(32768, L'\0');
    b.resize(GetModuleFileNameW(nullptr, b.data(), (DWORD)b.size()));
    return b;
}

std::vector<std::string> arguments()
{
    int n = 0;
    wchar_t** v = CommandLineToArgvW(GetCommandLineW(), &n);
    std::vector<std::string> out;
    for (int i = 1; i < n; i++) out.push_back(utf8(v[i]));
    LocalFree(v);
    return out;
}

fs::path programs_dir()
{
    const fs::path p = known(FOLDERID_UserProgramFiles);
    return p.empty() ? known(FOLDERID_LocalAppData) / "Programs" : p;
}

std::vector<fs::path> drives()
{
    std::vector<fs::path> out;
    const DWORD bits = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        const std::wstring d = { (wchar_t)(L'A' + i), L':', L'\\' };
        if ((bits >> i & 1) && GetDriveTypeW(d.c_str()) != DRIVE_NO_ROOT_DIR) out.push_back(d);
    }
    return out;
}

Fonts fonts()
{
    const fs::path f = known(FOLDERID_Fonts);
    return { f / "segoeui.ttf", f / "seguisb.ttf", 1.33f };
}

std::string download(const std::string& url, const fs::path& file, std::atomic<double>& frac, const std::atomic<bool>& cancel)
{
    const std::string kNoAnswer = "Sony's server does not answer. Try again later or choose a file.";
    const std::wstring u = from_utf8(url).wstring();
    URL_COMPONENTS c = { sizeof c };
    c.dwHostNameLength = c.dwUrlPathLength = (DWORD)-1;
    if (!WinHttpCrackUrl(u.c_str(), 0, 0, &c)) return kNoAnswer;
    const std::wstring host(c.lpszHostName, c.dwHostNameLength), path(c.lpszUrlPath, c.dwUrlPathLength);
    Http s, conn, r;
    s.h = WinHttpOpen(L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (s.h) WinHttpSetTimeouts(s.h, 10000, 10000, 15000, 15000);
    conn.h = s.h ? WinHttpConnect(s.h, host.c_str(), c.nPort, 0) : nullptr;
    r.h = conn.h ? WinHttpOpenRequest(conn.h, L"GET", path.c_str(), nullptr, nullptr, nullptr,
                                      c.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    if (!r.h || !WinHttpSendRequest(r.h, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(r.h, nullptr)) return kNoAnswer;
    DWORD code = 0, n = sizeof code;
    WinHttpQueryHeaders(r.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &n, nullptr);
    if (code != 200) return kNoAnswer;
    DWORD total = 0;
    n = sizeof total;
    WinHttpQueryHeaders(r.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &total, &n, nullptr);
    std::ofstream o(file, std::ios::binary);
    if (!o) return "Cannot write " + utf8(file) + ".";
    std::vector<char> buf(1 << 16);
    for (uint64_t done = 0;;) {
        if (cancel) return "cancelled";
        DWORD got = 0;
        if (!WinHttpReadData(r.h, buf.data(), (DWORD)buf.size(), &got)) return kNoAnswer;
        if (!got) return total && done != total ? kNoAnswer : "";
        o.write(buf.data(), got);
        if (!o) return "Cannot write " + utf8(file) + ".";
        done += got;
        if (total) frac = (double)done / total;
    }
}

std::string register_app(const fs::path& dir, const std::string& name, const std::string& version, uint64_t bytes, bool menu, bool desktop)
{
    const fs::path exe = dir / "Launcher.exe";
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key(name).c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return "Windows did not accept the entry in the list of apps.";
    auto text = [&](const wchar_t* name, const std::wstring& v) {
        RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    };
    auto number = [&](const wchar_t* name, DWORD v) { RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof v); };
    text(L"DisplayName", from_utf8(name).wstring());
    text(L"DisplayVersion", from_utf8(version).wstring());
    text(L"DisplayIcon", exe.wstring());
    text(L"InstallLocation", dir.wstring());
    text(L"UninstallString", L"\"" + exe.wstring() + L"\" --uninstall");
    number(L"EstimatedSize", (DWORD)(bytes >> 10));
    number(L"NoModify", 1);
    number(L"NoRepair", 1);
    RegCloseKey(k);
    const bool a = shortcut(FOLDERID_Programs, name, exe, menu), b = shortcut(FOLDERID_Desktop, name, exe, desktop);
    return a && b ? "" : "Windows did not accept a shortcut.";
}

void registered_version(const fs::path& dir, const std::string& name, const std::string& version)
{
    const std::wstring v = from_utf8(version).wstring();
    if (same_dir(registered_dir(name), dir))
        RegSetKeyValueW(HKEY_CURRENT_USER, key(name).c_str(), L"DisplayVersion", REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}

void unregister_app(const fs::path& dir, const std::string& name)
{
    shortcut(FOLDERID_Programs, name, dir / "Launcher.exe", false);
    shortcut(FOLDERID_Desktop, name, dir / "Launcher.exe", false);
    if (same_dir(registered_dir(name), dir)) RegDeleteKeyW(HKEY_CURRENT_USER, key(name).c_str());
    if (name != kOldName) unregister_app(dir, kOldName);
}

fs::path registered_dir(const std::string& name)
{
    wchar_t buf[2048] = {};
    DWORD n = sizeof buf;
    return RegGetValueW(HKEY_CURRENT_USER, key(name).c_str(), L"InstallLocation", RRF_RT_REG_SZ, nullptr, buf, &n) == ERROR_SUCCESS ? fs::path(buf) : fs::path();
}

fs::path registered_before() { return registered_dir(kOldName); }

void rename_app(const fs::path& dir, const std::string& name)
{
    if (!same_dir(registered_dir(kOldName), dir)) return;
    const fs::path exe = dir / "Launcher.exe";
    wchar_t version[64] = {};
    DWORD n = sizeof version, kb = 0, m = sizeof kb;
    RegGetValueW(HKEY_CURRENT_USER, key(kOldName).c_str(), L"DisplayVersion", RRF_RT_REG_SZ, nullptr, version, &n);
    RegGetValueW(HKEY_CURRENT_USER, key(kOldName).c_str(), L"EstimatedSize", RRF_RT_REG_DWORD, nullptr, &kb, &m);
    const bool menu = has_shortcut(FOLDERID_Programs, kOldName, exe), desktop = has_shortcut(FOLDERID_Desktop, kOldName, exe);
    if (!register_app(dir, name, utf8(fs::path(version)), (uint64_t)kb << 10, menu, desktop).empty()) return;
    unregister_app(dir, kOldName);
}

void window_edge(void* native, bool light)
{
    const HWND h = (HWND)native;
    const DWORD round = 2 /* DWMWCP_ROUND */;
    const BOOL dark = !light;       // decides how bright Windows draws the line
    const MARGINS shadow = { 0, 0, 1, 0 };
    DwmSetWindowAttribute(h, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);   // Windows 10 ignores it
    DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    DwmExtendFrameIntoClientArea(h, &shadow);
}

bool recycle(const fs::path& p)
{
    std::wstring from = p.wstring();
    from.push_back(0);              // a list, ended by an empty name
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    // Windows asks by itself where a drive has no bin.
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT | FOF_NOERRORUI;
    return !SHFileOperationW(&op) && !op.fAnyOperationsAborted;
}

void open(const fs::path& folder) { ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

void reveal(const fs::path& file)
{
    ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + file.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

static std::map<std::wstring, HANDLE> g_doors;

bool first(const fs::path& exe)
{
    std::wstring n = exe.wstring();
    CharLowerBuffW(n.data(), (DWORD)n.size());
    if (g_doors.count(n)) return true;
    wchar_t name[64];
    swprintf(name, 64, L"NHL Legacy launcher %016zx", std::hash<std::wstring>()(n));
    const HANDLE door = CreateEventW(nullptr, FALSE, FALSE, name);
    if (!door) return true;
    if (GetLastError() != ERROR_ALREADY_EXISTS) { g_doors[n] = door; return true; }
    AllowSetForegroundWindow(ASFW_ANY);         // we have the right to the front, it does not
    SetEvent(door);
    CloseHandle(door);
    return false;
}

bool knocked()
{
    bool any = false;
    for (const auto& [name, door] : g_doors) any |= WaitForSingleObject(door, 0) == WAIT_OBJECT_0;
    return any;
}

int exit_code(int pid, int sdl)
{
    const HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    DWORD code = (DWORD)sdl;
    if (h) { GetExitCodeProcess(h, &code); CloseHandle(h); }
    return (int)code;
}

void raise(int pid)
{
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        DWORD owner = 0;
        GetWindowThreadProcessId(w, &owner);
        if (owner != (DWORD)p || !IsWindowVisible(w)) return TRUE;
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        return FALSE;
    }, pid);
}

int refresh_rate(int monitor)
{
    struct Search { int left; std::wstring name; } s = { monitor, {} };
    if (monitor > 0)
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
            Search& s = *(Search*)p;
            if (--s.left) return TRUE;
            MONITORINFOEXW i = {};
            i.cbSize = sizeof i;
            if (GetMonitorInfoW(m, &i)) s.name = i.szDevice;
            return FALSE;
        }, (LPARAM)&s);
    DEVMODEW mode = {};
    mode.dmSize = sizeof mode;
    if (!EnumDisplaySettingsExW(s.name.empty() ? nullptr : s.name.c_str(), ENUM_CURRENT_SETTINGS, &mode, 0)) return 0;
    return mode.dmDisplayFrequency > 1 ? (int)mode.dmDisplayFrequency : 0;     // 0 and 1: the hardware's own, whatever that is
}

std::vector<std::string> microphones()
{
    std::vector<std::string> names;
    Com com;
    Ref<IMMDeviceEnumerator> all;
    Ref<IMMDeviceCollection> list;
    UINT count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all.p))) ||
        FAILED(all->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &list.p)) || FAILED(list->GetCount(&count))) return names;
    for (UINT i = 0; i < count; i++) {
        Ref<IMMDevice> device;
        Ref<IPropertyStore> about;
        PROPVARIANT name;
        PropVariantInit(&name);
        if (SUCCEEDED(list->Item(i, &device.p)) && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &about.p)) &&
            SUCCEEDED(about->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR) names.push_back(utf8(name.pwszVal));
        PropVariantClear(&name);
    }
    return names;
}

bool start(const fs::path& exe, const std::vector<std::string>& args, const fs::path& cwd)
{
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    for (const std::string& a : args) cmd += L" \"" + from_utf8(a).wstring() + L"\"";
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
}  // namespace plat
