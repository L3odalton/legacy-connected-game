// [LC] nhllegacy.exe --lc_unpack=<game folder> [--lc_unpack_to=<folder>]: unpacks the disc's EB
// archives into <game folder>\_compiled, the loose files the game mounts as cache: and that
// roster and menu changes are made from. Our launcher runs it once after it has copied the disc,
// in place of the Windows programs RinkSide's installer runs for this step. The archive format is
// the one launcher/builder/src/mac_archives.rs reads:
//
//   archive  "EB\0\3", u32 files, u32 flags, u32 names offset, ..., u8 name record width at 20,
//            u8 folder record width at 21; all numbers big-endian. Per file at 48 + 16 i:
//            u32 offset / 16, u32 packed size (0: stored), u32 size. Name records: u16 folder
//            index, name; folder records follow them on a 16-byte boundary.
//   file     stored, or "chunkzip" / "chunklzx": u32 version 2 at 8, u32 size at 12, u32 block at
//            16, then from 40 per block: u32 n, u32 kind, n bytes, padded to 16, plus 8.
//            Kind 4 stored, 1 raw deflate (chunkzip), 3 XMem LZX (chunklzx): frames of a 2-byte
//            packed size and 32768 bytes, or 0xFF, u16 size, u16 packed size; one dictionary of
//            128 KiB per block.
//
// BIG4 archives stay as they are (the game reads them itself). While it works a line per step
// goes to stdout, {"done":0.42}, and the last line is {"files":n} or {"error":"..."}. The files
// are made in <folder>.new and moved into place when all are there.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <shellapi.h>

#include <rex/system/lzx.h>

namespace {

namespace fs = std::filesystem;

struct Bad : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct View {
  const uint8_t *p = nullptr;
  size_t n = 0;
  const uint8_t *part(size_t at, size_t len) const {
    if (at > n || len > n - at) throw Bad("archive cut short");
    return p + at;
  }
  uint32_t word(size_t at) const {
    const uint8_t *b = part(at, 4);
    return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
  }
  uint32_t half(size_t at) const {
    const uint8_t *b = part(at, 2);
    return uint32_t(b[0]) << 8 | b[1];
  }
  bool starts(const char *s) const { return n >= std::strlen(s) && std::memcmp(p, s, std::strlen(s)) == 0; }
};

// Raw deflate (RFC 1951) into out, which must come out at exactly `want` bytes.
class Inflate {
 public:
  Inflate(const uint8_t *in, size_t n, std::vector<uint8_t> &out, size_t want) : in_(in), n_(n), out_(out), want_(want) {}
  void Run() {
    for (bool last = false; !last;) {
      last = Bits(1) != 0;
      switch (Bits(2)) {
      case 0: Stored(); break;
      case 1: Fixed(); break;
      case 2: Dynamic(); break;
      default: throw Bad("deflate: block type");
      }
    }
    if (out_.size() != want_) throw Bad("deflate: size");
  }

 private:
  struct Huffman {
    uint16_t count[16] = {}, symbol[288] = {};
    void Build(const uint8_t *length, int n) {
      std::fill(std::begin(count), std::end(count), uint16_t(0));
      for (int i = 0; i < n; i++) count[length[i]]++;
      count[0] = 0;
      uint16_t offs[16] = {};
      for (int i = 1; i < 16; i++) offs[i] = uint16_t(offs[i - 1] + count[i - 1]);
      for (int i = 0; i < n; i++)
        if (length[i]) symbol[offs[length[i]]++] = uint16_t(i);
    }
  };
  uint32_t Bits(int need) {
    while (have_ < need) {
      if (at_ >= n_) throw Bad("deflate: input cut short");
      hold_ |= uint32_t(in_[at_++]) << have_;
      have_ += 8;
    }
    const uint32_t v = hold_ & ((1u << need) - 1);
    hold_ >>= need;
    have_ -= need;
    return v;
  }
  int Decode(const Huffman &h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
      code |= int(Bits(1));
      const int count = h.count[len];
      if (code - count < first) return h.symbol[index + (code - first)];
      index += count;
      first += count;
      first <<= 1;
      code <<= 1;
    }
    throw Bad("deflate: code");
  }
  void Put(uint8_t b) {
    if (out_.size() >= want_) throw Bad("deflate: too long");
    out_.push_back(b);
  }
  void Stored() {
    hold_ = 0;
    have_ = 0;
    if (n_ - at_ < 4) throw Bad("deflate: stored block");
    const unsigned len = in_[at_] | in_[at_ + 1] << 8, inv = in_[at_ + 2] | in_[at_ + 3] << 8;
    at_ += 4;
    if ((len ^ 0xFFFF) != inv || n_ - at_ < len) throw Bad("deflate: stored block");
    for (unsigned i = 0; i < len; i++) Put(in_[at_++]);
  }
  void Codes(const Huffman &lit, const Huffman &dist) {
    static const uint16_t kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
      int s = Decode(lit);
      if (s < 256) {
        Put(uint8_t(s));
      } else if (s == 256) {
        return;
      } else {
        s -= 257;
        if (s >= 29) throw Bad("deflate: length");
        const unsigned len = kLenBase[s] + Bits(kLenExtra[s]);
        const int d = Decode(dist);
        if (d >= 30) throw Bad("deflate: distance");
        const size_t back = kDistBase[d] + Bits(kDistExtra[d]);
        if (back > out_.size()) throw Bad("deflate: distance");
        for (unsigned i = 0; i < len; i++) Put(out_[out_.size() - back]);
      }
    }
  }
  void Fixed() {
    uint8_t len[288 + 30];
    int i = 0;
    for (; i < 144; i++) len[i] = 8;
    for (; i < 256; i++) len[i] = 9;
    for (; i < 280; i++) len[i] = 7;
    for (; i < 288; i++) len[i] = 8;
    for (; i < 288 + 30; i++) len[i] = 5;
    Huffman lit, dist;
    lit.Build(len, 288);
    dist.Build(len + 288, 30);
    Codes(lit, dist);
  }
  void Dynamic() {
    static const uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const int nlen = int(Bits(5)) + 257, ndist = int(Bits(5)) + 1, ncode = int(Bits(4)) + 4;
    if (nlen > 286 || ndist > 30) throw Bad("deflate: counts");
    uint8_t len[286 + 30] = {};
    for (int i = 0; i < ncode; i++) len[kOrder[i]] = uint8_t(Bits(3));
    Huffman code;
    code.Build(len, 19);
    std::memset(len, 0, sizeof(len));
    for (int i = 0; i < nlen + ndist;) {
      const int s = Decode(code);
      if (s < 16) {
        len[i++] = uint8_t(s);
        continue;
      }
      uint8_t value = 0;
      int repeat;
      if (s == 16) {
        if (i == 0) throw Bad("deflate: repeat");
        value = len[i - 1];
        repeat = 3 + int(Bits(2));
      } else if (s == 17) {
        repeat = 3 + int(Bits(3));
      } else {
        repeat = 11 + int(Bits(7));
      }
      if (i + repeat > nlen + ndist) throw Bad("deflate: repeat");
      while (repeat--) len[i++] = value;
    }
    Huffman lit, dist;
    lit.Build(len, nlen);
    dist.Build(len + nlen, ndist);
    Codes(lit, dist);
  }

  const uint8_t *in_;
  size_t n_, at_ = 0;
  std::vector<uint8_t> &out_;
  size_t want_;
  uint32_t hold_ = 0;
  int have_ = 0;
};

// One block of XMem LZX: the frames' headers go, their packed bytes are one LZX stream.
void Xmem(View src, std::vector<uint8_t> &out, size_t count) {
  std::vector<uint8_t> stream;
  stream.reserve(src.n);
  size_t at = 0, sized = 0;
  while (sized < count) {
    size_t header = 2, frame = 32768, packed;
    if (*src.part(at, 1) == 0xFF) {
      header = 5;
      frame = src.half(at + 1);
      packed = src.half(at + 3);
    } else {
      packed = src.half(at);
    }
    if (frame == 0 || frame > 32768 || frame > count - sized) throw Bad("lzx: frame");
    const uint8_t *data = src.part(at + header, packed);
    stream.insert(stream.end(), data, data + packed);
    at += header + packed;
    sized += frame;
  }
  out.resize(count);
  if (lzx_decompress(stream.data(), stream.size(), out.data(), count, 128 * 1024, nullptr, 0) != 0)
    throw Bad("lzx: stream");
}

std::vector<uint8_t> Unpack(View b) {
  const bool zip = b.starts("chunkzip");
  if (!zip && !b.starts("chunklzx")) return std::vector<uint8_t>(b.p, b.p + b.n);
  const size_t size = b.word(12), block = b.word(16);
  if (b.word(8) != 2 || block == 0 || block > 1024 * 1024) throw Bad("chunk header");
  std::vector<uint8_t> out, buf;
  out.reserve(size);
  size_t at = 40;
  for (size_t start = 0; start < size; start += block) {
    const size_t n = b.word(at), kind = b.word(at + 4), count = std::min(block, size - start);
    const View data{b.part(at + 8, n), n};
    buf.clear();
    if (kind == 4 && n == count) {
      buf.assign(data.p, data.p + n);
    } else if (kind == 1 && zip) {
      buf.reserve(count);
      Inflate(data.p, data.n, buf, count).Run();
    } else if (kind == 3 && !zip) {
      Xmem(data, buf, count);
    } else {
      throw Bad("chunk kind");
    }
    out.insert(out.end(), buf.begin(), buf.end());
    at = ((at + n + 15) & ~size_t(15)) + 8;
  }
  return out;
}

struct Mapped {
  HANDLE file = INVALID_HANDLE_VALUE, map = nullptr;
  View view;
  explicit Mapped(const fs::path &p) {
    file = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw Bad("cannot open " + p.filename().string());
    LARGE_INTEGER size;
    GetFileSizeEx(file, &size);
    if (size.QuadPart == 0) return;
    map = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    void *at = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0) : nullptr;
    if (!at) throw Bad("cannot read " + p.filename().string());
    view = {static_cast<const uint8_t *>(at), size_t(size.QuadPart)};
  }
  ~Mapped() {
    if (view.p) UnmapViewOfFile(view.p);
    if (map) CloseHandle(map);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
  }
};

std::string Name(const uint8_t *p, size_t n) { return std::string(reinterpret_cast<const char *>(p), strnlen(reinterpret_cast<const char *>(p), n)); }

// A name from an archive, made safe: relative, and nowhere out of the folder.
fs::path Safe(const fs::path &root, const std::string &rel) {
  fs::path out = root;
  size_t at = 0;
  while (at <= rel.size()) {
    size_t end = rel.find_first_of("/\\", at);
    if (end == std::string::npos) end = rel.size();
    const std::string part = rel.substr(at, end - at);
    at = end + 1;
    if (part.empty() || part == ".") continue;
    if (part == ".." || part.find(':') != std::string::npos) throw Bad("unsafe name " + rel);
    out /= part;
  }
  if (out == root) throw Bad("empty name");
  return out;
}

struct Job {
  View data;
  fs::path to;
};

size_t UnpackAll(const fs::path &game, const fs::path &to) {
  std::vector<fs::path> archives;
  for (const char *folder : {"", "gamedata", "gamedata/anim"}) {
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(game / folder, ec)) {
      std::wstring ext = e.path().extension().wstring();
      std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
      if (e.is_regular_file() && ext == L".big") archives.push_back(e.path());
    }
  }
  if (archives.empty()) throw Bad("no archives in the game folder");
  std::sort(archives.begin(), archives.end());
  uint64_t total = 0, before = 0;
  for (const auto &p : archives) total += fs::file_size(p);
  const fs::path fresh = fs::path(to).concat(L".new");
  std::error_code ec;
  fs::remove_all(fresh, ec);
  fs::create_directories(fresh);
  size_t made = 0;
  for (const auto &path : archives) {
    Mapped m(path);
    const View &b = m.view;
    const uint64_t base = before;
    before += b.n;
    if (b.starts("BIG4")) continue;
    if (b.n < 4 || std::memcmp(b.p, "EB\0\3", 4) != 0) throw Bad(path.filename().string() + ": not an archive of the game");
    const size_t files = b.word(4), flags = b.word(8), names = b.word(12), width = *b.part(20, 1), fw = *b.part(21, 1);
    if (width < 3 || files > 100000 || (flags & 0x10200)) throw Bad(path.filename().string() + ": unknown archive form");
    const size_t folders = (names + files * width + 15) & ~size_t(15);
    std::vector<Job> jobs(files);
    for (size_t i = 0; i < files; i++) {
      const uint8_t *record = b.part(names + i * width, width);
      const size_t folder_at = folders + (size_t(record[0]) << 8 | record[1]) * fw;
      const std::string folder = Name(b.part(folder_at, fw), fw), file = Name(record + 2, width - 2);
      const size_t pos = 48 + i * 16, packed = b.word(pos + 4), span = packed ? packed : b.word(pos + 8), offset = size_t(b.word(pos)) * 16;
      jobs[i] = {{b.part(offset, span), span}, Safe(fresh, folder.empty() || folder == "." ? file : folder + "/" + file)};
      if (packed && !jobs[i].data.starts("chunkzip") && !jobs[i].data.starts("chunklzx")) throw Bad(path.filename().string() + ": unknown packing");
    }
    std::atomic<size_t> next{0}, bytes{0};
    std::mutex mu;
    std::string error;
    std::vector<std::thread> workers;
    for (unsigned w = 0; w < std::max(1u, std::thread::hardware_concurrency()); w++)
      workers.emplace_back([&] {
        for (;;) {
          const size_t i = next.fetch_add(1);
          if (i >= jobs.size()) return;
          {
            std::lock_guard lock(mu);
            if (!error.empty()) return;
          }
          try {
            const auto out = Unpack(jobs[i].data);
            fs::create_directories(jobs[i].to.parent_path());
            std::ofstream f(jobs[i].to, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char *>(out.data()), std::streamsize(out.size()));
            f.close();
            if (!f) throw Bad("cannot write (drive full?)");
          } catch (const std::exception &e) {
            std::lock_guard lock(mu);
            if (error.empty()) error = jobs[i].to.filename().string() + ": " + e.what();
            return;
          }
          bytes += jobs[i].data.n;
        }
      });
    // Progress while the workers run: the bytes of the archives read so far.
    std::thread report([&] {
      while (next.load() < jobs.size()) {
        std::printf("{\"done\":%.4f}\n", double(base + bytes.load()) / double(total));
        std::fflush(stdout);
        Sleep(200);
      }
    });
    for (auto &w : workers) w.join();
    report.join();
    if (!error.empty()) throw Bad(error);
    made += files;
  }
  fs::remove_all(to, ec);
  fs::rename(fresh, to);
  return made;
}

}  // namespace

namespace lc {

// Runs the unpack command when the program was started with it, and ends the program.
void RunUnpackCommand() {
  int argc = 0;
  wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  fs::path game, to;
  for (int i = 1; argv && i < argc; i++) {
    const std::wstring a = argv[i];
    if (a.rfind(L"--lc_unpack=", 0) == 0) game = a.substr(12);
    else if (a.rfind(L"--lc_unpack_to=", 0) == 0) to = a.substr(15);
  }
  if (game.empty()) return;
  if (to.empty()) to = game / "_compiled";
  int code = 0;
  try {
    const size_t made = UnpackAll(game, to);
    std::printf("{\"files\":%zu}\n", made);
  } catch (const std::exception &e) {
    std::string why = e.what();
    for (char &c : why)
      if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20) c = ' ';
    std::printf("{\"error\":\"%s\"}\n", why.c_str());
    code = 1;
  }
  std::fflush(stdout);
  ExitProcess(UINT(code));
}

}  // namespace lc

namespace {
// Before the app starts: the command needs no window, no runtime and no game.
const struct RunAtStart {
  RunAtStart() { lc::RunUnpackCommand(); }
} run_at_start;
}  // namespace
