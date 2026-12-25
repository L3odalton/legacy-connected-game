// Custom Audio ("My Music"). The game lists the console's playlists, asks the music player (XMP) to
// play one, and takes the PCM back through XMPCaptureOutput to mix it itself. Here the playlists are
// the sub-folders of NHL_MUSIC_DIR, Media Foundation decodes them, and a feeder thread calls the
// game's capture callback in real time. The SDK only forwards the calls (title_media.h).
//
// Game side: MusicBox, sub_835F9000..sub_835FD000.

#include "shared/media/user_music.h"

#if !defined(_WIN32) && !defined(__linux__)

namespace nhl::user_music {
void Install(const std::filesystem::path&) {}
void Shutdown() {}
bool HasGoalHorn(int) { return false; }
}  // namespace nhl::user_music

#else

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#ifdef _WIN32
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#else
#include "shared/app/linux/music_file.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <rex/kernel/xam/title_media.h>
#include <rex/logging.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/thread_state.h>
#include <rex/system/xthread.h>

#ifdef _WIN32
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "propsys.lib")
#endif

namespace nhl::user_music {
namespace {

// XMP messages (app 0xFA).  // assumed: the names; the arguments are read from the game's wrappers.
constexpr uint32_t kMsgContinue = 0x00070003;
constexpr uint32_t kMsgStop = 0x00070004;
constexpr uint32_t kMsgPause = 0x00070005;
constexpr uint32_t kMsgNext = 0x00070006;
constexpr uint32_t kMsgPrevious = 0x00070007;
constexpr uint32_t kMsgSetPlaybackBehavior = 0x00070008;
constexpr uint32_t kMsgGetStatus = 0x00070009;
constexpr uint32_t kMsgGetCurrentSong = 0x0007000E;
constexpr uint32_t kMsgOpenPlaylists = 0x00070025;   // fills the enumerator's private data
constexpr uint32_t kMsgPlaylistEnum = 0x00070026;    // open message of the playlist enumerator
constexpr uint32_t kMsgPlayPlaylist = 0x0007003B;
constexpr uint32_t kMsgCaptureOutput = 0x0007003D;

constexpr uint32_t kXmpApp = 0xFA;
constexpr uint32_t kNotifyStateChanged = 0x0A000001;
constexpr uint32_t kOk = 0;
constexpr uint32_t kFail = 0x80004005;
enum : uint32_t { kIdle = 0, kPlaying = 1, kPaused = 2 };

// A playlist record is 820 bytes with its name at +572; the game copies the name into buffers of
// 40 UTF-16 units.  // assumed: the first 572 bytes can stay zero.
constexpr uint32_t kPlaylistSize = 820;
constexpr uint32_t kPlaylistName = 572;
constexpr size_t kNameUnits = 40;

// Song record: handle, 572 bytes, title, artist, album (the game compares these three), two more
// texts, then track, duration in ms (the game reads +980) and format.
// assumed: the layout apart from those offsets.
constexpr uint32_t kSongSize = 992;
constexpr uint32_t kSongTitle = 576;
constexpr uint32_t kSongAlbum = 736;
constexpr uint32_t kSongTrack = 976;
constexpr uint32_t kSongDuration = 980;
constexpr uint32_t kSongFormat = 984;

constexpr uint32_t kRate = 48000;          // assumed: the game plays the captured PCM at 48 kHz
constexpr uint32_t kChunkFrames = 256;     // assumed: stereo float frames, interleaved ...
constexpr uint32_t kChunkBytes = 2048;     // ... as the game copies 2048 bytes per call
// The game buffers 4 x 4096 frames; silence behind the last song lets them play out.
constexpr uint32_t kTailFrames = 4 * 4096;
#ifdef _WIN32
constexpr wchar_t kSeparator = L'\\';
#else
constexpr wchar_t kSeparator = L'/';
#endif
constexpr float kHornGain = 3.981f;  // +12 dB, as the PS3 port plays the season's horns

// ---- Media Foundation decoding (ported from the PS3 port's nhl_usermusic.cpp) -------------------
#ifdef _WIN32
void MfThreadInit() {
  static thread_local bool s_done = false;
  if (s_done) return;
  s_done = true;
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // RPC_E_CHANGED_MODE is fine
  static std::once_flag s_once;
  std::call_once(s_once, [] { MFStartup(MF_VERSION, MFSTARTUP_LITE); });
}
#endif

struct Decoder {
#ifdef _WIN32
  IMFSourceReader* rd = nullptr;
#else
  nhl::app::MusicFile file;
#endif
  uint32_t src_rate = kRate, src_ch = 2;
  bool eof = false;
  std::vector<float> src;  // stereo frames at src_rate, not yet resampled
  double src_pos = 0.0;    // fractional read position in src
  std::vector<float> out;  // stereo frames at 48 kHz, ready
  size_t out_pos = 0;      // frames already handed out from 'out'

#ifndef _WIN32
  bool Open(const std::wstring& path) {
    if (!file.Open(path)) return false;
    src_rate = file.rate();
    return true;
  }
  uint32_t DurationMs() const { return file.DurationMs(); }
  // Decodes one more piece into 'src'. false once the file has ended.
  bool Pull() {
    if (eof || !file.Read(src)) {
      eof = true;
      return false;
    }
    Resample(false);
    return true;
  }
#else
  ~Decoder() {
    if (rd) rd->Release();
  }

  bool Open(const std::wstring& path) {
    MfThreadInit();
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &rd)) || !rd) return false;
    rd->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    rd->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
    // Ask for 48 kHz stereo float; if the reader won't convert, take float at the source rate and
    // resample here.
    auto try_type = [&](bool full) {
      IMFMediaType* t = nullptr;
      if (FAILED(MFCreateMediaType(&t))) return false;
      t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
      t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
      if (full) {
        t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
        t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
        t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 8);
        t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kRate * 8);
      }
      const HRESULT hr =
          rd->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, t);
      t->Release();
      return SUCCEEDED(hr);
    };
    if (!try_type(true) && !try_type(false)) return false;
    IMFMediaType* cur = nullptr;
    if (FAILED(rd->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &cur)))
      return false;
    GUID sub = {};
    cur->GetGUID(MF_MT_SUBTYPE, &sub);
    src_rate = MFGetAttributeUINT32(cur, MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
    src_ch = MFGetAttributeUINT32(cur, MF_MT_AUDIO_NUM_CHANNELS, 2);
    const uint32_t bits = MFGetAttributeUINT32(cur, MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
    cur->Release();
    return sub == MFAudioFormat_Float && bits == 32 && src_rate && src_ch;
  }

  uint32_t DurationMs() {
    PROPVARIANT v;
    PropVariantInit(&v);
    uint32_t ms = 0;
    if (rd && SUCCEEDED(rd->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),
                                                     MF_PD_DURATION, &v)) &&
        v.vt == VT_UI8)
      ms = static_cast<uint32_t>(v.uhVal.QuadPart / 10000);
    PropVariantClear(&v);
    return ms;
  }

  // Decodes one more sample into 'src'. false once the stream has ended.
  bool Pull() {
    if (eof || !rd) {
      eof = true;
      return false;
    }
    DWORD flags = 0;
    IMFSample* s = nullptr;
    const HRESULT hr = rd->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0,
                                      nullptr, &flags, nullptr, &s);
    if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) {
      if (s) s->Release();
      eof = true;
      return false;
    }
    if (!s) return true;  // gap / stream tick
    IMFMediaBuffer* b = nullptr;
    if (SUCCEEDED(s->ConvertToContiguousBuffer(&b)) && b) {
      BYTE* p = nullptr;
      DWORD len = 0;
      if (SUCCEEDED(b->Lock(&p, nullptr, &len))) {
        const float* f = reinterpret_cast<const float*>(p);
        const size_t frames = len / (4 * src_ch);
        for (size_t i = 0; i < frames; ++i) {
          const float* fr = f + i * src_ch;
          float l = fr[0], r = src_ch > 1 ? fr[1] : fr[0];
          if (src_ch > 2) {  // fold centre/surrounds in at -3 dB
            float c = 0;
            for (uint32_t k = 2; k < src_ch; ++k) c += fr[k];
            c *= 0.7071f / static_cast<float>(src_ch - 2);
            l += c;
            r += c;
          }
          src.push_back(l);
          src.push_back(r);
        }
        b->Unlock();
      }
      b->Release();
    }
    s->Release();
    Resample(false);
    return true;
  }
#endif

  void Resample(bool flush) {
    const size_t n = src.size() / 2;
    if (src_rate == kRate) {
      out.insert(out.end(), src.begin(), src.end());
      src.clear();
      return;
    }
    const double step = static_cast<double>(src_rate) / kRate;
    while (src_pos + 1.0 < static_cast<double>(n) || (flush && src_pos < static_cast<double>(n))) {
      const size_t i = static_cast<size_t>(src_pos);
      const double fr = src_pos - static_cast<double>(i);
      const size_t j = (i + 1 < n) ? i + 1 : i;
      out.push_back(static_cast<float>(src[2 * i] + (src[2 * j] - src[2 * i]) * fr));
      out.push_back(static_cast<float>(src[2 * i + 1] + (src[2 * j + 1] - src[2 * i + 1]) * fr));
      src_pos += step;
    }
    const size_t drop = std::min<size_t>(static_cast<size_t>(src_pos), n);
    src.erase(src.begin(), src.begin() + 2 * drop);
    src_pos -= static_cast<double>(drop);
  }

  size_t Ready() const { return out.size() / 2 - out_pos; }

  // Makes at least 'want' frames ready, or as many as remain.
  void Fill(size_t want) {
    while (Ready() < want && Pull()) {
    }
    if (eof && !src.empty()) {
      Resample(true);
      src.clear();
    }
    if (out_pos > 1u << 16) {  // compact
      out.erase(out.begin(), out.begin() + 2 * out_pos);
      out_pos = 0;
    }
  }
};

// ---- library ------------------------------------------------------------------------------------
struct Playlist {
  std::wstring name;                // cut to what the game holds
  std::vector<std::wstring> songs;  // full paths
  bool horn = false;                // a goal horn: hidden, plays once, at its own level
  // assumed: the game stops a horn as it does the player's own lists, so playing once is enough.
};

std::wstring g_horn_dir;  // set by Install, before the game starts

std::wstring HornFile(int team) { return g_horn_dir + kSeparator + std::to_wstring(team) + L".mp3"; }

std::wstring MusicRoot() {
#ifdef _WIN32
  const wchar_t* e = _wgetenv(L"NHL_MUSIC_DIR");
  return e ? e : L"";
#else
  const char* e = std::getenv("NHL_MUSIC_DIR");
  return e ? std::filesystem::path(e).wstring() : L"";
#endif
}

bool HasRoot() {
  const std::wstring root = MusicRoot();
  if (root.empty()) return false;
  const DWORD a = GetFileAttributesW(root.c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool HasHornDir() {
  if (g_horn_dir.empty()) return false;
  const DWORD a = GetFileAttributesW(g_horn_dir.c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::vector<std::pair<std::wstring, bool>> ListDir(const std::wstring& dir) {  // name, is_dir; sorted
  std::vector<std::pair<std::wstring, bool>> out;
#ifndef _WIN32
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    std::wstring name = entry.path().filename().wstring();
    if (!name.starts_with(L'.')) out.emplace_back(std::move(name), entry.is_directory(ec));
  }
#else
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return out;
  do {
    const std::wstring n = fd.cFileName;
    if (n == L"." || n == L"..") continue;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) continue;
    out.emplace_back(n, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
  } while (FindNextFileW(h, &fd));
  FindClose(h);
#endif
  std::sort(out.begin(), out.end(),
            [](auto& a, auto& b) { return _wcsicmp(a.first.c_str(), b.first.c_str()) < 0; });
  return out;
}

bool IsAudio(const std::wstring& name) {
  const size_t p = name.find_last_of(L'.');
  if (p == std::wstring::npos) return false;
  for (const wchar_t* ext : {L".mp3", L".m4a", L".aac", L".mp4", L".wav", L".wma", L".flac"})
    if (_wcsicmp(name.c_str() + p, ext) == 0) return true;
  return false;
}

std::vector<Playlist> Scan() {
  std::vector<Playlist> lists;
  const std::wstring root = MusicRoot();
  if (root.empty()) return lists;  // ListDir("") would list the drive's root
  for (auto& [name, is_dir] : ListDir(root)) {
    // EA Trax is where the menu soundtrack comes from, not one of the player's lists.
    if (!is_dir || _wcsicmp(name.c_str(), L"EA Trax") == 0) continue;
    Playlist list;
    list.name = name.substr(0, kNameUnits - 1);
    const std::wstring dir = root + kSeparator + name;
    for (auto& [song, song_is_dir] : ListDir(dir))
      if (!song_is_dir && IsAudio(song)) list.songs.push_back(dir + kSeparator + song);
    if (!list.songs.empty()) lists.push_back(std::move(list));
  }
  return lists;
}

std::string Utf8(const std::wstring& w) {
#ifndef _WIN32
  return std::filesystem::path(w).string();
#else
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                    nullptr, nullptr);
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr,
                      nullptr);
  return s;
#endif
}

// ---- guest memory -------------------------------------------------------------------------------
uint8_t* Guest(uint32_t address) { return REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t*>(address); }

uint32_t Load32(uint32_t address) {
  uint32_t v;
  std::memcpy(&v, Guest(address), 4);
  return _byteswap_ulong(v);
}

void Store32(uint8_t* p, uint32_t v) {
  v = _byteswap_ulong(v);
  std::memcpy(p, &v, 4);
}

// A zero-terminated UTF-16BE field of kNameUnits units.
void StoreText(uint8_t* p, const std::wstring& text) {
  const size_t n = std::min(text.size(), kNameUnits - 1);
  for (size_t i = 0; i < n; ++i) {
    p[2 * i] = static_cast<uint8_t>(text[i] >> 8);
    p[2 * i + 1] = static_cast<uint8_t>(text[i]);
  }
}

std::wstring LoadText(uint32_t address) {
  std::wstring text;
  const uint8_t* p = Guest(address);
  for (size_t i = 0; i < kNameUnits; ++i) {
    const wchar_t c = static_cast<wchar_t>(p[2 * i] << 8 | p[2 * i + 1]);
    if (!c) break;
    text.push_back(c);
  }
  return text;
}

// ---- player -------------------------------------------------------------------------------------
struct Player {
  std::mutex mutex;  // everything below
  uint32_t state = kIdle;
  bool shuffle = false;
  bool no_repeat = false;
  Playlist list;
  std::vector<size_t> order;
  size_t at = 0;
  std::unique_ptr<Decoder> decoder;
  uint32_t duration_ms = 0;
  uint32_t tail = 0;  // frames of silence still owed before going idle

  std::mutex capture_mutex;  // held while the game's callback runs
  uint32_t callback = 0, context = 0;
  uint32_t chunk = 0;  // guest buffer of one chunk
  rex::system::object_ref<rex::system::XHostThread> thread;
  std::atomic<bool> stop_thread{false};
};

Player& P() {
  static Player* player = new Player;  // never destroyed: the thread may outlive static teardown
  return *player;
}

void Notify(uint32_t state) { REX_KERNEL_STATE()->BroadcastNotification(kNotifyStateChanged, state); }

// Opens the song at p.at, going on past files that do not decode. Caller holds p.mutex.
bool OpenSong(Player& p) {
  for (; p.at < p.order.size(); ++p.at) {
    auto d = std::make_unique<Decoder>();
    const std::wstring& path = p.list.songs[p.order[p.at]];
    if (d->Open(path)) {
      p.duration_ms = d->DurationMs();
      p.decoder = std::move(d);
      return true;
    }
    REXLOG_WARN("[music] cannot decode {}", Utf8(path));
  }
  p.decoder.reset();
  return false;
}

// Moves 'step' songs on. false when the list is over. Caller holds p.mutex.
bool Skip(Player& p, int step) {
  const size_t n = p.order.size();
  if (!n) return false;
  if ((p.no_repeat || p.list.horn) && ((step > 0 && p.at + 1 >= n) || (step < 0 && p.at == 0))) return false;
  p.at = (p.at + n + step) % n;
  return OpenSong(p);
}

// The next 2048 bytes for the game. false when there is nothing to hand over.
bool MakeChunk(uint8_t* dst, float gain, bool* changed, uint32_t* state) {
  Player& p = P();
  std::lock_guard<std::mutex> lock(p.mutex);
  if (p.state != kPlaying) return false;
  std::memset(dst, 0, kChunkBytes);
  uint32_t frames = 0;
  while (frames < kChunkFrames && p.decoder) {
    Decoder& d = *p.decoder;
    d.Fill(kChunkFrames);
    const size_t n = std::min<size_t>(d.Ready(), kChunkFrames - frames);
    const float* s = d.out.data() + 2 * d.out_pos;
    for (size_t i = 0; i < 2 * n; ++i) {
      const float f = std::clamp(s[i] * (p.list.horn ? kHornGain : gain), -8.0f, 8.0f);
      uint32_t v;
      std::memcpy(&v, &f, 4);
      Store32(dst + 8 * frames + 4 * i, v);  // assumed: big-endian float, left then right
    }
    d.out_pos += n;
    frames += static_cast<uint32_t>(n);
    if (frames < kChunkFrames && d.eof && !d.Ready()) {
      if (Skip(p, 1)) {
        *changed = true;
      } else {
        p.decoder.reset();
        p.tail = kTailFrames;
      }
    }
  }
  if (!p.decoder) {
    if (p.tail > kChunkFrames) {
      p.tail -= kChunkFrames;
    } else {
      p.state = kIdle;
      *changed = true;
    }
  }
  *state = p.state;
  return true;
}

void Feed() {
  Player& p = P();
  const char* env = std::getenv("NHL_USERMUSIC_GAIN");
  const double db = env && *env ? std::atof(env) : 12.0;
  const float gain = static_cast<float>(std::pow(10.0, std::clamp(db, -30.0, 30.0) / 20.0));
  auto* thread = rex::system::XThread::GetCurrentThread();
  auto* dispatcher = REX_KERNEL_STATE()->function_dispatcher();
  using clock = std::chrono::steady_clock;
  const auto period = std::chrono::nanoseconds(1000000000ull * kChunkFrames / kRate);
  auto due = clock::now();
  while (!p.stop_thread) {
    std::this_thread::sleep_until(due);
    due += period;
    // After a stall, do not flood the game's four buffers to catch up.
    if (clock::now() - due > 16 * period) due = clock::now();
    bool changed = false;
    uint32_t state = kIdle;
    {
      std::lock_guard<std::mutex> capture(p.capture_mutex);
      if (p.callback && MakeChunk(Guest(p.chunk), gain, &changed, &state)) {
        // sub_835F9CE8(data, ?, valid): copies the data while r5 is not zero.
        // assumed: r4 is the context.
        uint64_t args[] = {p.chunk, p.context, kChunkBytes};
        dispatcher->Execute(thread->thread_state(), p.callback, args, 3);
      }
    }
    if (changed) Notify(state);
  }
}

// XMPCaptureOutput {client, callback, context, title renders}; a zero callback ends it.
uint32_t Capture(uint32_t args) {
  Player& p = P();
  const uint32_t callback = Load32(args + 4);
  std::lock_guard<std::mutex> capture(p.capture_mutex);
  p.callback = callback;
  p.context = Load32(args + 8);
  if (!callback) return kOk;
  REXLOG_INFO("[music] capture started (callback {:08X}, context {:08X}, title renders {})",
              callback, p.context, Load32(args + 12));
  if (!p.chunk) p.chunk = REX_KERNEL_MEMORY()->SystemHeapAlloc(kChunkBytes);
  if (!p.chunk) return kFail;
  if (!p.thread) {
    p.thread = rex::system::object_ref<rex::system::XHostThread>(
        new rex::system::XHostThread(REX_KERNEL_STATE(), 128 * 1024, 0, [] {
          Feed();
          return 0;
        }));
    p.thread->set_name("User Music");
    p.thread->Create();
  }
  return kOk;
}

// {client, playlist record}
uint32_t PlayPlaylist(uint32_t args) {
  const std::wstring name = LoadText(args + 4 + kPlaylistName);
  Player& p = P();
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(p.mutex);
    p.state = kIdle;
    p.decoder.reset();
    std::vector<Playlist> lists;
    if (!name.empty() && name[0] == 1) {  // "\x01goal<team>", see goal_horn.cpp
      const int team = name.size() > 5 ? _wtoi(name.c_str() + 5) : -1;
      if (HasGoalHorn(team)) lists.push_back({name, {HornFile(team)}, true});
    } else {
      lists = Scan();
    }
    for (Playlist& list : lists) {
      if (list.name != name) continue;
      p.list = std::move(list);
      p.order.resize(p.list.songs.size());
      for (size_t i = 0; i < p.order.size(); ++i) p.order[i] = i;
      if (p.shuffle) {
        static std::mt19937 rng{std::random_device{}()};
        std::shuffle(p.order.begin(), p.order.end(), rng);
      }
      p.at = 0;
      p.tail = 0;
      found = OpenSong(p);
      break;
    }
    if (found) p.state = kPlaying;
  }
  REXLOG_INFO("[music] play playlist \"{}\": {}", Utf8(name), found ? "playing" : "not found");
  if (!found) return kFail;
  Notify(kPlaying);
  return kOk;
}

// {client, 0, song record}
uint32_t GetCurrentSong(uint32_t args) {
  Player& p = P();
  std::lock_guard<std::mutex> lock(p.mutex);
  const uint32_t info = Load32(args + 8);
  if (!info || !p.decoder) return kFail;
  const std::wstring& path = p.list.songs[p.order[p.at]];
  std::wstring title = path.substr(path.find_last_of(kSeparator) + 1);
  title.resize(title.find_last_of(L'.'));
  if (p.list.horn) title = L"Goal Horn";  // the file is named by the team number
  uint8_t* out = Guest(info);
  std::memset(out, 0, kSongSize);
  Store32(out, static_cast<uint32_t>(p.order[p.at]) + 1);
  StoreText(out + kSongTitle, title);
  StoreText(out + kSongAlbum, p.list.horn ? std::wstring() : p.list.name);
  Store32(out + kSongTrack, static_cast<uint32_t>(p.order[p.at]) + 1);
  Store32(out + kSongDuration, p.duration_ms);
  Store32(out + kSongFormat, 1);  // assumed: the game does not care (1 = MP3)
  return kOk;
}

uint32_t Transport(uint32_t message) {
  Player& p = P();
  uint32_t state;
  {
    std::lock_guard<std::mutex> lock(p.mutex);
    switch (message) {
      case kMsgStop:
        p.state = kIdle;
        p.decoder.reset();
        break;
      case kMsgPause:
        if (p.state == kPlaying) p.state = kPaused;
        break;
      case kMsgContinue:
        if (p.state == kPaused) p.state = kPlaying;
        break;
      default:  // next, previous
        if (p.state == kIdle) return kFail;
        if (Skip(p, message == kMsgNext ? 1 : -1)) {
          p.state = kPlaying;
        } else {
          p.state = kIdle;
          p.decoder.reset();
        }
        break;
    }
    state = p.state;
  }
  Notify(state);
  return kOk;
}

// ---- the SDK's hooks ----------------------------------------------------------------------------
bool OnXmpMessage(uint32_t message, uint32_t buffer_ptr, uint32_t* result) {
  if (!HasRoot() && !HasHornDir()) return false;
  Player& p = P();
  switch (message) {
    case kMsgOpenPlaylists:
      *result = kOk;  // the items are handed out when the enumerator is made
      return true;
    case kMsgPlayPlaylist:
      *result = PlayPlaylist(buffer_ptr);
      return true;
    case kMsgCaptureOutput:
      *result = Capture(buffer_ptr);
      return true;
    case kMsgGetCurrentSong:
      *result = GetCurrentSong(buffer_ptr);
      return true;
    case kMsgSetPlaybackBehavior: {  // {client, mode, repeat, flags}
      std::lock_guard<std::mutex> lock(p.mutex);
      p.shuffle = Load32(buffer_ptr + 4) == 1;    // assumed: 1 = shuffle
      p.no_repeat = Load32(buffer_ptr + 8) == 1;  // assumed: 1 = no repeat
      *result = kOk;
      return true;
    }
    case kMsgGetStatus: {  // {client, state*}
      std::lock_guard<std::mutex> lock(p.mutex);
      Store32(Guest(Load32(buffer_ptr + 4)), p.state);
      *result = kOk;
      return true;
    }
    case kMsgContinue:
    case kMsgStop:
    case kMsgPause:
    case kMsgNext:
    case kMsgPrevious:
      *result = Transport(message);
      return true;
    default:
      return false;
  }
}

bool OnEnumerate(uint32_t app_id, uint32_t open_message, uint32_t* item_size,
                 std::vector<uint8_t>* items) {
  if (app_id != kXmpApp || open_message != kMsgPlaylistEnum || (!HasRoot() && !HasHornDir()))
    return false;
  const std::vector<Playlist> lists = Scan();
  *item_size = kPlaylistSize;
  items->assign(lists.size() * kPlaylistSize, 0);
  for (size_t i = 0; i < lists.size(); ++i)
    StoreText(items->data() + i * kPlaylistSize + kPlaylistName, lists[i].name);
  REXLOG_INFO("[music] playlist enumeration: {} playlists in {}", lists.size(), Utf8(MusicRoot()));
  return true;
}

}  // namespace

void Install(const std::filesystem::path& horn_dir) {
  g_horn_dir = horn_dir.wstring();
  // The hooks look for the folders at every message and leave the SDK's answer without them.
  if (MusicRoot().empty() && g_horn_dir.empty()) return;
  rex::kernel::xam::SetTitleMediaHooks({&OnXmpMessage, &OnEnumerate});
}

bool HasGoalHorn(int team) {
  if (team < 0 || team >= 32 || g_horn_dir.empty()) return false;
  const DWORD a = GetFileAttributesW(HornFile(team).c_str());
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

void Shutdown() {
  Player& p = P();
  if (!p.thread) return;
  p.stop_thread = true;
  p.thread->Wait(0, 0, 0, nullptr);
  p.thread.reset();
}

}  // namespace nhl::user_music

#endif  // _WIN32
