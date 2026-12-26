// Mod install from a drop on the launcher (or its Add button): see import_mod() in mod_list.h.
//
// A mod is a folder as the game reads it (mod_content) and is installed as it is. A file for the server
// is one too: the game's files are in its xbox folder.
#include "mod_list.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <vector>

#include "miniz.h"

namespace fs = std::filesystem;

namespace {

bool ieq(const std::wstring& a, const wchar_t* b) { return _wcsicmp(a.c_str(), b) == 0; }

// A mod name becomes a folder name.
std::string clean_name(std::string s)
{
    for (char& c : s)
        if (strchr("<>:\"/\\|?*", c) || (unsigned char)c < 32) c = '_';
    while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    while (!s.empty() && (s.front() == ' ' || s.front() == '.')) s.erase(s.begin());
    return s.empty() ? "Mod" : s;
}

struct Progress {
    std::atomic<double>* frac;
    const std::atomic<bool>* cancel;
    uint64_t total = 0, done = 0;
    void add(uint64_t n)
    {
        done += n;
        if (frac && total) *frac = std::min(1.0, (double)done / (double)total);
        if (cancel && *cancel) throw std::runtime_error("cancelled");
    }
};

void copy_one(const fs::path& from, const fs::path& to)
{
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    if (!CopyFileW(from.c_str(), to.c_str(), FALSE))
        throw std::runtime_error("cannot copy " + narrow(from.filename().wstring()));
}

// .zip -> dir. Entries whose paths would leave dir are skipped.
void unzip(const fs::path& zip, const fs::path& dir, Progress& pr)
{
    FILE* f = _wfopen(zip.c_str(), L"rb");
    if (!f) throw std::runtime_error("cannot open the zip");
    _fseeki64(f, 0, SEEK_END);
    const uint64_t size = (uint64_t)_ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    mz_zip_archive z = {};
    if (!mz_zip_reader_init_cfile(&z, f, size, 0)) {
        fclose(f);
        throw std::runtime_error("this zip cannot be read (damaged, or not a .zip)");
    }
    std::string err;
    const mz_uint n = mz_zip_reader_get_num_files(&z);
    mz_zip_archive_file_stat st;
    for (mz_uint i = 0; i < n; i++)
        if (mz_zip_reader_file_stat(&z, i, &st) && !st.m_is_directory) pr.total += st.m_uncomp_size;
    try {
        for (mz_uint i = 0; i < n && err.empty(); i++) {
            if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
            if (st.m_is_encrypted) { err = "the zip is password-protected; extract it first, then drop the folder"; break; }
            std::string name = st.m_filename;
            std::replace(name.begin(), name.end(), '\\', '/');
            if (!name.empty() && name.back() == '/') continue;   // a folder entry written with '\' (Windows zippers)
            bool safe = name.find(':') == std::string::npos && !name.empty() && name[0] != '/';
            for (size_t a = 0; safe && a <= name.size();) {
                size_t b = name.find('/', a);
                if (b == std::string::npos) b = name.size();
                const std::string c = name.substr(a, b - a);
                safe = c != "..";
                a = b + 1;
            }
            if (!safe) continue;
            const fs::path out = dir / fs::path(widen(name));
            std::error_code ec;
            fs::create_directories(out.parent_path(), ec);
            FILE* o = _wfopen(out.c_str(), L"wb");
            if (!o) { err = "cannot write " + name; break; }
            const bool ok = mz_zip_reader_extract_to_cfile(&z, i, o, 0);
            if (fclose(o) != 0 || !ok) { err = "cannot extract " + name + " (unsupported compression? try extracting it first)"; break; }
            pr.add(st.m_uncomp_size);
        }
    } catch (...) {
        mz_zip_reader_end(&z);
        fclose(f);
        throw;
    }
    mz_zip_reader_end(&z);
    fclose(f);
    if (!err.empty()) throw std::runtime_error(err);
}

// Runs a program that unpacks something, to its end.
void run_unpacker(const std::wstring& exe, std::wstring cmd, Progress& pr)
{
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) throw std::runtime_error("cannot unpack it");
    DWORD code = 1;
    while (WaitForSingleObject(pi.hProcess, 100) == WAIT_TIMEOUT)
        if (pr.cancel && *pr.cancel) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 5000); }
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (pr.cancel && *pr.cancel) throw std::runtime_error("cancelled");
    if (code) throw std::runtime_error("cannot unpack it");
}

// .rar and .7z -> dir, with the tar that comes with Windows.
void unpack(const fs::path& file, const fs::path& dir, Progress& pr)
{
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::error_code ec;
    fs::create_directories(dir, ec);
    run_unpacker(std::wstring(sys) + L"\\tar.exe", L"tar.exe -xf \"" + file.wstring() + L"\" -C \"" + dir.wstring() + L"\"", pr);
}

struct Built {
    std::string name;
    int files = 0;
    bool roster = false;
};

// Swaps what was built under .incoming\new in. A mod of the same name is replaced; it keeps its
// place and state. New ones go on top (in pack order), so the newest install wins.
std::string swap_in(const fs::path& inst, const fs::path& mods, const fs::path& stage, const std::vector<Built>& found,
                    std::string* summary, std::vector<std::string>* names)
{
    std::error_code ec;
    std::vector<std::string> order, added;
    for (const ModInfo& m : list_mods(inst.wstring())) order.push_back(m.name);
    std::string text;
    int k = 0;
    for (const Built& m : found) {
        const fs::path dst = mods / fs::path(widen(m.name)), built = stage / "new" / fs::path(widen(m.name));
        const bool existed = fs::exists(dst, ec);
        const fs::path old = stage / ("old" + std::to_string(k++));
        if (existed) {
            fs::rename(dst, old, ec);
            if (ec) throw std::runtime_error("cannot replace mods\\" + m.name + " (is a file in it open?)");
        }
        fs::rename(built, dst, ec);
        if (ec) {
            std::error_code ec2;
            if (existed) fs::rename(old, dst, ec2);   // put the old version back
            throw std::runtime_error("cannot move the mod into mods\\" + m.name);
        }
        bool listed = false;
        for (const std::string& o : order) listed |= _stricmp(o.c_str(), m.name.c_str()) == 0;
        if (!listed) added.push_back(m.name);
        if (!existed || names) set_mod_enabled(inst.wstring(), m.name, true);
        if (names) names->push_back(m.name);
        text += (text.empty() ? "" : "; ") + std::string(existed ? "Updated " : "Installed ") + m.name + " (" +
                std::to_string(m.files) + (m.files == 1 ? " file" : " files") + (m.roster ? ", with a roster" : "") + ")";
    }
    order.insert(order.begin(), added.begin(), added.end());
    set_mod_order(inst.wstring(), order);
    fs::remove_all(stage, ec);
    if (summary) *summary = text;
    return "";
}

std::vector<fs::path> folders_in(const fs::path& dir)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); it != fs::directory_iterator(); it.increment(ec)) {
        const std::wstring n = it->path().filename().wstring();
        if (it->is_directory(ec) && !ieq(n, L"__MACOSX") && n.rfind(L".", 0) != 0 && n.rfind(L"_", 0) != 0) out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool is_mod(const fs::path& dir)
{
    std::error_code ec;
    if (fs::is_regular_file(dir / "mod.json", ec)) return true;
    for (const char* d : { "files", "db", "fe", "rendering", "audio", "sfx", "movies", "cs", "ai", "goal_horns" })
        if (fs::is_directory(dir / d, ec)) return true;
    return false;
}

// The folder with the game's files in a file made for the server, "" in any other.
fs::path server_file(const fs::path& root)
{
    std::vector<fs::path> at = folders_in(root);
    if (at.size() != 1) at.clear();
    at.push_back(root);
    std::error_code ec;
    for (const fs::path& d : at)
        if (fs::is_directory(d / "xbox", ec) && is_mod(d / "xbox")) return d / "xbox";
    return {};
}

std::string run(const fs::path& inst, const fs::path& src, Progress& pr, std::string* summary, std::vector<std::string>* names)
{
    std::error_code ec;
    const fs::path mods = mods_dir(inst.wstring()), stage = mods / ".incoming";
    fs::remove_all(stage, ec);
    fs::create_directories(stage, ec);
    if (!fs::exists(src, ec)) throw std::runtime_error("it is not there any more");

    std::wstring ext = src.extension().wstring();
    for (wchar_t& c : ext) c = (wchar_t)towlower(c);
    const bool dir = fs::is_directory(src, ec);
    const bool packed = !dir && (ext == L".rar" || ext == L".7z");
    if (!dir && !packed && ext != L".zip") throw std::runtime_error("no game files found in it");

    fs::path root = src;
    if (!dir) {
        root = stage / "unzipped";
        if (packed) unpack(src, root, pr);
        else unzip(src, root, pr);
    }
    const fs::path name = dir ? src.filename() : src.stem();
    const fs::path served = server_file(root);
    if (!served.empty()) root = served;     // the rest of it is for the server

    // The drop is a mod or holds them; an archive often has one folder around that.
    std::vector<std::pair<fs::path, fs::path>> found;    // source folder, name
    if (is_mod(root)) {
        found.push_back({ root, name });
    } else {
        std::vector<fs::path> in = folders_in(root);
        if (in.size() == 1 && !is_mod(in[0])) in = folders_in(in[0]);
        for (const fs::path& d : in)
            if (is_mod(d)) found.push_back({ d, d.filename() });
    }
    if (found.empty()) throw std::runtime_error("no game files found in it");

    std::vector<std::vector<fs::path>> files(found.size());
    pr.done = 0;
    pr.total = 0;
    for (size_t i = 0; i < found.size(); i++)
        for (auto it = fs::recursive_directory_iterator(found[i].first, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it->is_directory(ec)) {
                if (ieq(it->path().filename().wstring(), L"__MACOSX")) it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file(ec) || folder_junk(it->path())) continue;
            files[i].push_back(it->path());
            pr.total += it->file_size(ec);
        }

    std::vector<Built> built;
    std::set<std::string> used;
    for (size_t i = 0; i < found.size(); i++) {
        Built m;
        m.name = clean_name(narrow(found[i].second.wstring()));
        // The game takes no folder that starts with '_' or '.' for a mod.
        while (!m.name.empty() && (m.name.front() == '_' || m.name.front() == '.' || m.name.front() == ' ')) m.name.erase(m.name.begin());
        const std::string base = m.name = clean_name(m.name);
        for (int k = 2; !used.insert(m.name).second; k++) m.name = base + " - " + std::to_string(k);
        const fs::path from = found[i].first, out = stage / "new" / fs::path(widen(m.name)), content = mod_content(from);
        fs::create_directories(out, ec);
        for (const fs::path& f : files[i]) {
            const fs::path rel = f.lexically_relative(content), to = out / f.lexically_relative(from);
            const uint64_t n = fs::file_size(f, ec);
            if (!dir) {   // unzipped into .incoming: same disk, just move it
                fs::create_directories(to.parent_path(), ec);
                fs::rename(f, to, ec);
                if (ec) copy_one(f, to);
            } else {
                copy_one(f, to);
            }
            // Counted like list_mods does.
            const bool roster = ieq(rel.generic_wstring(), L"db/nhlng.db");
            m.roster |= roster;
            if (!roster && !rel.empty() && *rel.begin() != ".." && (content != from || rel.has_parent_path())) m.files++;
            pr.add(n);
        }
        // The 3D textures of a season come in pieces.
        const fs::path in = content == from ? out : out / content.lexically_relative(from);
        if (fs::is_regular_file(in / "parts" / "index", ec)) {
            run_unpacker((inst / "lcconnect.exe").wstring(), L"lcconnect.exe unpack -dir \"" + in.wstring() + L"\"", pr);
            m.files = 0;
            for (auto it = fs::recursive_directory_iterator(in, ec); it != fs::recursive_directory_iterator(); it.increment(ec))
                m.files += it->is_regular_file(ec) && it->path() != in / "db" / "nhlng.db";
        }
        built.push_back(m);
    }
    return swap_in(inst, mods, stage, built, summary, names);
}

}  // namespace

std::string import_mod(const std::wstring& install_dir, const std::wstring& src, std::atomic<double>* frac,
                       const std::atomic<bool>* cancel, std::string* summary, std::vector<std::string>* names)
{
    Progress pr{ frac, cancel };
    const fs::path inst = install_dir;
    try {
        return run(inst, src, pr, summary, names);
    } catch (const std::exception& e) {
        std::error_code ec;
        fs::remove_all(mods_dir(install_dir) / ".incoming", ec);
        return e.what();
    }
}
