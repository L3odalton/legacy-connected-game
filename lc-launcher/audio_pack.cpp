// #321 Audio packs (see audio_pack.h).
#include "audio_pack.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <initializer_list>
#include <vector>

#include "mod_list.h"
#include "miniz.h"

namespace fs = std::filesystem;

namespace {

bool is_song_name(const fs::path& p)
{
    std::wstring e = p.extension().wstring();
    for (auto& c : e) c = (wchar_t)towlower(c);
    for (const wchar_t* ok : { L".mp3", L".m4a", L".aac", L".mp4", L".wav", L".wma", L".flac" })
        if (e == ok) return true;
    return false;
}

bool zip_name_safe(const std::string& name)
{
    if (name.empty() || name[0] == '/' || name.find(':') != std::string::npos) return false;
    for (size_t a = 0; a <= name.size();) {
        size_t e = name.find('/', a);
        if (e == std::string::npos) e = name.size();
        if (name.compare(a, e - a, "..") == 0 && e - a == 2) return false;
        a = e + 1;
    }
    return true;
}

}  // namespace

std::vector<AudioPackItem> scan_audio_pack(const std::wstring& install_dir)
{
    const fs::path music = fs::path(install_dir) / "music";
    std::vector<AudioPackItem> items;
    std::error_code ec;
    AudioPackItem loose;
    loose.label = "Loose songs in the music folder";
    for (fs::directory_iterator it(music, ec), end; !ec && it != end; it.increment(ec)) {
        const std::wstring n = it->path().filename().wstring();
        if (n.rfind(L".", 0) == 0) continue;
        if (it->is_directory(ec)) {
            AudioPackItem i;
            i.folder = n;
            i.label = narrow(n);
            std::error_code e2;
            for (fs::recursive_directory_iterator r(it->path(), e2), e3; !e2 && r != e3; r.increment(e2))
                if (r->is_regular_file(e2)) { i.bytes += r->file_size(e2); i.songs += is_song_name(r->path()); }
            items.push_back(std::move(i));
        } else if (it->is_regular_file(ec)) {
            loose.bytes += it->file_size(ec);
            loose.songs += is_song_name(it->path());
        }
    }
    std::sort(items.begin(), items.end(), [](const AudioPackItem& a, const AudioPackItem& b) {
        return _wcsicmp(a.folder.c_str(), b.folder.c_str()) < 0;
    });
    if (loose.songs) items.push_back(std::move(loose));
    return items;
}

std::string export_audio_pack(const std::wstring& install_dir, const std::vector<std::wstring>& folders,
                              std::wstring* out, std::string* summary)
{
    const fs::path inst(install_dir), music = inst / "music";
    std::error_code ec;
    std::vector<std::pair<std::string, fs::path>> files;   // zip name, source
    uint64_t bytes = 0;
    for (const std::wstring& folder : folders) {
        const fs::path dir = folder.empty() ? music : music / folder;
        if (!fs::is_directory(dir, ec)) continue;
        auto add = [&](const fs::path& p) {
            if (p.filename().wstring().rfind(L".", 0) == 0) return;
            std::string rel = narrow(fs::relative(p, music, ec).wstring());
            std::replace(rel.begin(), rel.end(), '\\', '/');
            files.push_back({ "music/" + rel, p });
            bytes += fs::file_size(p, ec);
        };
        if (folder.empty()) {
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec)) add(it->path());
        } else {
            for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec)) add(it->path());
        }
    }
    std::sort(files.begin(), files.end());

    if (files.empty()) return "nothing chosen to put in the pack";

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[64];
    swprintf(name, 64, L"Audio pack %04u-%02u-%02u %02u%02u%02u.nhlaudio", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
             st.wSecond);
    const fs::path dir = inst / "audio packs", path = dir / name;
    fs::create_directories(dir, ec);

    std::string info = "NHL Legacy audio pack 1\r\n";
    char line[160];
    snprintf(line, sizeof line, "made %04u-%02u-%02u %02u:%02u\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    info += line;
    info += "\r\nTo install it: launcher, Music, Import.\r\n\r\nFiles:\r\n";
    for (const auto& f : files) info += "  " + f.first.substr(6) + "\r\n";

    FILE* fp = _wfopen(path.c_str(), L"wb");
    if (!fp) return "cannot create " + narrow(path.wstring());
    mz_zip_archive z = {};
    std::string err;
    if (!mz_zip_writer_init_cfile(&z, fp, MZ_ZIP_FLAG_WRITE_ZIP64)) err = "zip init failed";
    if (err.empty() && !mz_zip_writer_add_mem(&z, "nhlaudio.txt", info.data(), info.size(), MZ_DEFAULT_LEVEL)) err = "zip: nhlaudio.txt";
    for (const auto& f : files) {
        if (!err.empty()) break;
        FILE* in = _wfopen(f.second.c_str(), L"rb");
        if (!in) { err = "cannot read " + f.first; break; }
        _fseeki64(in, 0, SEEK_END);
        const long long n = _ftelli64(in);
        _fseeki64(in, 0, SEEK_SET);
        // songs and covers are compressed already: stored, so export is disk speed
        if (!mz_zip_writer_add_cfile(&z, f.first.c_str(), in, (mz_uint64)n, nullptr, nullptr, 0, MZ_NO_COMPRESSION, nullptr, 0,
                                     nullptr, 0))
            err = "zip: cannot add " + f.first;
        fclose(in);
    }
    const bool ok = err.empty() && mz_zip_writer_finalize_archive(&z);
    mz_zip_writer_end(&z);
    fclose(fp);
    if (!ok) {
        fs::remove(path, ec);
        return err.empty() ? "zip finalize failed" : err;
    }
    if (out) *out = path.wstring();
    if (summary) {
        snprintf(line, sizeof line, "%zu files (%.0f MB)", files.size(), bytes / 1048576.0);
        *summary = "Saved " + narrow(path.filename().wstring()) + ": " + line + ".";
    }
    return "";
}

bool is_audio_pack(const std::wstring& path)
{
    fs::path p(path);
    std::wstring e = p.extension().wstring();
    for (auto& c : e) c = (wchar_t)towlower(c);
    if (e == L".nhlaudio") return true;
    if (e != L".zip") return false;
    mz_zip_archive z = {};
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (!f) return false;
    _fseeki64(f, 0, SEEK_END);
    const uint64_t size = (uint64_t)_ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    bool yes = false;
    if (mz_zip_reader_init_cfile(&z, f, size, 0)) {
        yes = mz_zip_reader_locate_file(&z, "nhlaudio.txt", nullptr, 0) >= 0;
        mz_zip_reader_end(&z);
    }
    fclose(f);
    return yes;
}

std::string import_audio_pack(const std::wstring& install_dir, const std::wstring& pack, std::string* summary)
{
    const fs::path music = fs::path(install_dir) / "music";
    FILE* f = _wfopen(pack.c_str(), L"rb");
    if (!f) return "cannot open the pack";
    _fseeki64(f, 0, SEEK_END);
    const uint64_t size = (uint64_t)_ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    mz_zip_archive z = {};
    if (!mz_zip_reader_init_cfile(&z, f, size, 0)) { fclose(f); return "the pack cannot be read (damaged?)"; }

    std::string err;
    int songs = 0;
    const mz_uint n = mz_zip_reader_get_num_files(&z);
    mz_zip_archive_file_stat st;
    for (mz_uint i = 0; i < n && err.empty(); i++) {
        if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
        if (st.m_is_encrypted) { err = "the pack is password-protected"; break; }
        std::string name = st.m_filename;
        std::replace(name.begin(), name.end(), '\\', '/');
        if (name.rfind("music/", 0) != 0 || name.back() == '/' || !zip_name_safe(name)) continue;
        const fs::path dst = music / fs::path(widen(name.substr(6)));
        std::error_code ec;
        fs::create_directories(dst.parent_path(), ec);
        const fs::path tmp = dst.wstring() + L".part";
        FILE* o = _wfopen(tmp.c_str(), L"wb");
        if (!o) { err = "cannot write " + name; break; }
        const bool ok = mz_zip_reader_extract_to_cfile(&z, i, o, 0);
        if (fclose(o) != 0 || !ok || !MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            _wremove(tmp.c_str());
            err = "cannot extract " + name;
            break;
        }
        songs++;
    }
    mz_zip_reader_end(&z);
    fclose(f);
    if (!err.empty()) return err;
    if (!songs) return "this is not an audio pack (no music)";
    if (summary) *summary = "Audio pack installed: " + std::to_string(songs) + (songs == 1 ? " file" : " files") + " added to your music folder.";
    return "";
}
