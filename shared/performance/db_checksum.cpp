// The game's database files (rosters, players, schedules) are read in blocks, each run through
// sub_8279E690: a CRC-32 (polynomial 0x04C11DB7, highest bit first, no final inversion) that looks
// up one byte at a time. After the title movie that is about 0.2 s in one go on the thread that
// draws, a picture that stands still. The same checksum, eight bytes at a time.
//
//   NHL_DB_CHECKSUM=0   the game's own code
//   NHL_DB_CHECKSUM=2   both, compared: logs a line for every megabyte and every difference
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"

#ifdef __APPLE__
REX_EXTERN(__imp__sub_8279E690);
#endif

namespace {

constexpr uint32_t kGuestTable = 0x83D947B8;  // 256 u32, built by the first call

// kTables[k][b]: the checksum of byte b followed by k zero bytes.
constexpr auto kTables = [] {
  std::array<std::array<uint32_t, 256>, 8> t{};
  for (uint32_t b = 0; b < 256; ++b) {
    uint32_t c = b << 24;
    for (int i = 0; i < 8; ++i) c = (c << 1) ^ ((c >> 31) ? 0x04C11DB7u : 0);
    t[0][b] = c;
  }
  for (size_t k = 1; k < 8; ++k) {
    for (uint32_t b = 0; b < 256; ++b) t[k][b] = (t[k - 1][b] << 8) ^ t[0][t[k - 1][b] >> 24];
  }
  return t;
}();

uint32_t Checksum(const uint8_t* p, uint32_t length, uint32_t crc) {
  const auto& t = kTables;
  for (; length >= 8; length -= 8, p += 8) {
    uint32_t a, b;
    std::memcpy(&a, p, 4);
    std::memcpy(&b, p + 4, 4);
    a = __builtin_bswap32(a) ^ crc;
    b = __builtin_bswap32(b);
    crc = t[7][a >> 24] ^ t[6][(a >> 16) & 255] ^ t[5][(a >> 8) & 255] ^ t[4][a & 255] ^
          t[3][b >> 24] ^ t[2][(b >> 16) & 255] ^ t[1][(b >> 8) & 255] ^ t[0][b & 255];
  }
  for (; length; --length) crc = (crc << 8) ^ t[0][(crc >> 24) ^ *p++];
  return crc;
}

}  // namespace

// r3 data, r4 length, r5 the checksum so far; answers the new one.
REX_HOOK_RAW(sub_8279E690) {
  static const int mode = [] {
    const char* v = std::getenv("NHL_DB_CHECKSUM");
    return v && *v ? std::atoi(v) : 1;
  }();
  // The first call also builds the game's table, and sets the checksum it starts with to -1.
  if (mode == 0 || REX_LOAD_U32(kGuestTable + 4) == 0) {
    __imp__sub_8279E690(ctx, base);
    return;
  }
  const uint32_t data = ctx.r3.u32, length = ctx.r4.u32;
  const auto t0 = std::chrono::steady_clock::now();
  const uint32_t crc = length ? Checksum(REX_RAW_ADDR(data), length, ctx.r5.u32) : ctx.r5.u32;
  if (mode != 2) {
    ctx.r3.u64 = crc;
    return;
  }
  const auto t1 = std::chrono::steady_clock::now();
  __imp__sub_8279E690(ctx, base);
  const auto t2 = std::chrono::steady_clock::now();
  // Diagnosis only: calls from two threads at once may blur the sums.
  static uint64_t calls = 0, bytes = 0, wrong = 0;
  static double ours = 0, stock = 0;
  const uint64_t before = bytes;
  ++calls;
  bytes += length;
  ours += std::chrono::duration<double, std::milli>(t1 - t0).count();
  stock += std::chrono::duration<double, std::milli>(t2 - t1).count();
  if (ctx.r3.u32 != crc) ++wrong;
  if (ctx.r3.u32 != crc || (before >> 20) != (bytes >> 20)) {
    REXLOG_INFO("[db-checksum] calls={} bytes={} wrong={} ms ours={:.1f} game={:.1f}", calls, bytes, wrong, ours, stock);
  }
}
