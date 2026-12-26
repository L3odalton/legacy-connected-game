// The layout of the frames is known from ealayer3 by Ben Moench (BSD, third_party/ealayer3/LICENSE).
#include "ealayer3.h"

#include <algorithm>
#include <cstring>

namespace {
struct Reader {
    const uint8_t* data;
    size_t bits, at = 0;
    uint32_t take(int n)        // up to 32
    {
        uint32_t v = 0;
        for (; n > 0; n--, at++) v = v << 1 | (at < bits ? data[at / 8] >> (7 - at % 8) & 1 : 0);
        return v;
    }
};

struct Writer {
    std::vector<uint8_t>& out;
    int used = 8;               // of the last byte
    void put(uint32_t v, int n)
    {
        for (int i = n - 1; i >= 0; i--) {
            if (used == 8) { out.push_back(0); used = 0; }
            out.back() |= (v >> i & 1) << (7 - used++);
        }
    }
};

void put32(std::vector<uint8_t>& v, size_t at, uint32_t n) { for (int i = 0; i < 4; i++) v[at + i] = (uint8_t)(n >> (24 - 8 * i)); }

constexpr int kRates[] = { 44100, 48000, 32000 };
constexpr int kBitrates[] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };     // kbit/s
constexpr uint32_t kFrame = 1152;       // samples
constexpr uint32_t kFirst = 47;         // what is left of the first frame after the decoder's delay

struct Channel { uint32_t scfsi = 0, size = 0, side = 0, side_end = 0; };
}  // namespace

std::string ealayer3_from_mp3(const std::vector<uint8_t>& mp3, std::vector<uint8_t>& sps)
{
    size_t p = 0;
    if (mp3.size() > 10 && !memcmp(mp3.data(), "ID3", 3)) p = 10 + ((size_t)mp3[6] << 21 | mp3[7] << 14 | mp3[8] << 7 | mp3[9]);
    sps.assign(12, 0);
    uint32_t frames = 0;
    int rate = 0, channels = 0;
    std::vector<uint8_t> main;          // the frames' data: a frame's may begin in the ones before it
    while (p + 4 <= mp3.size()) {
        const uint8_t* h = &mp3[p];
        if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) break;       // a tag at the end
        if ((h[1] & 0x1E) != 0x1A) return "not MPEG-1 Layer 3";
        const int bitrate = h[2] >> 4, rate_index = h[2] >> 2 & 3, mode = h[3] >> 6, mode_ext = h[3] >> 4 & 3;
        if (!bitrate || bitrate == 15 || rate_index == 3) return "a damaged frame header";
        const size_t size = 144000 * kBitrates[bitrate] / kRates[rate_index] + (h[2] >> 1 & 1), head = h[1] & 1 ? 4 : 6;
        const int n = mode == 3 ? 1 : 2;
        const size_t side = n == 1 ? 17 : 32;
        if (p + size > mp3.size()) break;                       // cut off
        if (size < head + side) return "a damaged frame";
        Reader r{ h + head, side * 8 };
        const size_t back = r.take(9);
        r.take(n == 1 ? 5 : 3);
        Channel c[2][2];
        for (int i = 0; i < n; i++) c[1][i].scfsi = r.take(4);
        uint32_t bits = 0;
        for (auto& granule : c)
            for (int i = 0; i < n; i++) {
                granule[i].size = r.take(12);
                granule[i].side = r.take(32);
                granule[i].side_end = r.take(15);
                bits += granule[i].size;
            }
        if (bits && back > main.size()) return "a frame before this one is missing";
        const size_t from = main.size() - std::min(back, main.size());
        main.insert(main.end(), h + head + side, h + size);
        p += size;
        if (!bits) continue;                                    // the encoder's note about the file
        Reader d{ main.data() + from, (main.size() - from) * 8 };
        if (bits > d.bits) return "a damaged frame";
        if (frames && (rate != kRates[rate_index] || channels != n)) return "the format changes inside of the file";
        rate = kRates[rate_index];
        channels = n;

        const size_t block = sps.size();
        sps.resize(block + 8);
        for (uint32_t g = 0; g < 2; g++) {
            const bool first = !frames && g;
            sps.push_back(first ? 0xEE : 0);                    // uncompressed samples follow: once, in the first block
            Writer w{ sps };
            w.put(3, 2);                                        // MPEG-1
            w.put(rate_index, 2);
            w.put(mode, 2);
            w.put(mode_ext, 2);
            w.put(g, 1);
            if (g) for (int i = 0; i < n; i++) w.put(c[g][i].scfsi, 4);
            for (int i = 0; i < n; i++) {
                w.put(c[g][i].size, 12);
                w.put(c[g][i].side, 32);
                w.put(c[g][i].side_end, 15);
            }
            for (uint32_t left = 0, i = 0; i < (uint32_t)n; i++)
                for (left = c[g][i].size; left;) {
                    const int k = (int)std::min(32u, left);
                    w.put(d.take(k), k);
                    left -= k;
                }
            if (first) {                                        // the first samples are silence, not the decoder's delay
                const size_t at = sps.size();
                sps.resize(at + 8 + kFirst * n * 2);
                put32(sps, at, kFirst);
            }
        }
        put32(sps, block, 0x44000000 | (uint32_t)(sps.size() - block));
        put32(sps, block + 4, frames ? kFrame : kFirst);
        frames++;
        if (main.size() > 4096) main.erase(main.begin(), main.end() - 511);     // the furthest a frame reaches back
    }
    if (!frames) return "no MP3 frames";
    put32(sps, 0, 0x4800000C);
    sps[4] = 0x15;                      // version 1, EALayer3
    sps[5] = (uint8_t)(4 * (channels - 1));
    sps[6] = (uint8_t)(rate >> 8);
    sps[7] = (uint8_t)rate;
    put32(sps, 8, 0x40000000 | (kFirst + (frames - 1) * kFrame));
    const uint32_t pad = (uint32_t)(4 - sps.size() % 4) % 4;    // the end block closes on a whole word
    const size_t end = sps.size();
    sps.resize(end + 4 + pad);
    put32(sps, end, 0x45000000 | (4 + pad));
    return "";
}
