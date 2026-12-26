// #321 Audio packs: one .nhlaudio file (a zip) with playlists, so a player can share
// up-to-date goal horns / goal songs / menu music in one drop.
//
//   nhlaudio.txt      what is inside (for people; the import only checks it exists)
//   music\...         the files of <install>\music (playlist folders, covers)
//
// The game knows a song by its path inside music\ (shared/media/user_music.cpp), so an import
// that puts the files at the same paths is the same music for it.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

// What could go in a pack: each playlist folder of music\ (and the loose songs).
struct AudioPackItem {
    std::wstring folder;    // name under music\, L"" = loose songs in music\ itself
    std::string label;      // UTF-8 for the UI
    int songs = 0;
    uint64_t bytes = 0;     // all its files (songs, covers)
};
std::vector<AudioPackItem> scan_audio_pack(const std::wstring& install_dir);

// <install>\audio packs\<name>.nhlaudio with the given playlist folders (L"" = loose
// songs). "" or an error; *out = the file written.
std::string export_audio_pack(const std::wstring& install_dir, const std::vector<std::wstring>& folders,
                              std::wstring* out, std::string* summary);
// True for a .nhlaudio file, or a .zip that holds nhlaudio.txt.
bool is_audio_pack(const std::wstring& path);
// Copies the pack's music into <install>\music (same names replaced, other songs kept).
std::string import_audio_pack(const std::wstring& install_dir, const std::wstring& pack, std::string* summary);
