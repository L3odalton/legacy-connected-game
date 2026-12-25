#include "shared/app/linux/music_file.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/frame.h"
}

namespace nhl::app {
namespace {

struct FrameHeader {
  size_t bytes = 0;
  uint32_t rate = 0, samples = 0;
};

// An MPEG audio layer III frame header at `p` (four bytes).
bool ParseHeader(const uint8_t* p, FrameHeader& out) {
  if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
  const int version = p[1] >> 3 & 3;  // 0: 2.5, 2: 2, 3: 1
  const int bitrate = p[2] >> 4, rate = p[2] >> 2 & 3;
  if (version == 1 || (p[1] >> 1 & 3) != 1 || bitrate == 0 || bitrate == 15 || rate == 3) return false;
  static constexpr uint16_t kRate1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
  static constexpr uint16_t kRate2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
  static constexpr uint32_t kSample[] = {44100, 48000, 32000};
  const bool one = version == 3;
  out.rate = kSample[rate] >> (one ? 0 : version == 2 ? 1 : 2);
  out.samples = one ? 1152 : 576;
  out.bytes = size_t(out.samples / 8) * (one ? kRate1 : kRate2)[bitrate] * 1000 / out.rate + (p[2] >> 1 & 1);
  return true;
}

uint32_t Le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint32_t Le16(const uint8_t* p) { return uint32_t(p[0] | p[1] << 8); }

}  // namespace

struct MusicFile::Impl {
  std::vector<uint8_t> data;
  size_t at = 0, end = 0;
  uint32_t rate = 0;
  uint64_t frames = 0;  // in all

  // WAV
  bool wav = false, is_float = false;
  uint32_t channels = 0, bits = 0;

  // MP3
  AVCodecContext* codec = nullptr;
  AVPacket* packet = nullptr;
  AVFrame* frame = nullptr;
  ~Impl() {
    avcodec_free_context(&codec);
    av_packet_free(&packet);
    av_frame_free(&frame);
  }

  bool OpenWav() {
    if (end < 12 || std::memcmp(&data[8], "WAVE", 4) != 0) return false;
    for (size_t p = 12; p + 8 <= data.size();) {
      const size_t size = Le32(&data[p + 4]), body = p + 8;
      if (std::memcmp(&data[p], "fmt ", 4) == 0 && size >= 16 && body + size <= data.size()) {
        uint32_t format = Le16(&data[body]);
        if (format == 0xFFFE && size >= 26) format = Le16(&data[body + 24]);
        channels = Le16(&data[body + 2]);
        rate = Le32(&data[body + 4]);
        bits = Le16(&data[body + 14]);
        is_float = format == 3;
        if (!(format == 1 && (bits == 16 || bits == 24 || bits == 32)) && !(is_float && bits == 32)) return false;
      } else if (std::memcmp(&data[p], "data", 4) == 0 && channels && rate) {
        at = body;
        end = std::min(data.size(), body + size);
        frames = (end - at) / (channels * bits / 8);
        return wav = true;
      }
      p = body + size + (size & 1);
    }
    return false;
  }

  // The next frame from `at` on; bytes that are none are skipped. A header counts when another
  // one follows its frame, or the file ends there.
  bool NextFrame(FrameHeader& h) {
    for (; at + 4 <= end; ++at) {
      if (!ParseHeader(&data[at], h) || at + h.bytes > end || h.bytes < 4) continue;
      FrameHeader next;
      const size_t then = at + h.bytes;
      if (then + 4 > end || ParseHeader(&data[then], next)) return true;
    }
    return false;
  }

  bool OpenMp3() {
    if (end > 10 && std::memcmp(&data[0], "ID3", 3) == 0)
      at = 10 + (size_t(data[6] & 0x7F) << 21 | size_t(data[7] & 0x7F) << 14 | size_t(data[8] & 0x7F) << 7 |
                 size_t(data[9] & 0x7F));
    if (end > 128 && std::memcmp(&data[end - 128], "TAG", 3) == 0) end -= 128;
    const size_t start = at;
    FrameHeader h;
    while (NextFrame(h)) {
      if (!rate) rate = h.rate;
      frames += h.samples;
      at += h.bytes;
    }
    at = start;
    if (!rate) return false;
    const AVCodec* decoder = avcodec_find_decoder(AV_CODEC_ID_MP3);
    codec = decoder ? avcodec_alloc_context3(decoder) : nullptr;
    packet = av_packet_alloc();
    frame = av_frame_alloc();
    return codec && packet && frame && avcodec_open2(codec, decoder, nullptr) == 0;
  }

  bool ReadWav(std::vector<float>& out) {
    const size_t sample = bits / 8, step = sample * channels;
    const size_t n = std::min<size_t>(4096, (end - at) / step);
    auto value = [&](size_t p) {
      const uint8_t* b = &data[p];
      if (is_float) {
        float f;
        std::memcpy(&f, b, 4);
        return f;
      }
      if (bits == 16) return float(int16_t(Le16(b))) / 32768.f;
      if (bits == 24) return float(int32_t(uint32_t(b[0]) << 8 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 24)) / 2147483648.f;
      return float(int32_t(Le32(b))) / 2147483648.f;
    };
    for (size_t i = 0; i < n; ++i, at += step) {
      out.push_back(value(at));
      out.push_back(value(channels > 1 ? at + sample : at));
    }
    return n != 0;
  }

  bool ReadMp3(std::vector<float>& out) {
    FrameHeader h;
    if (!NextFrame(h)) return false;
    // The decoder reads a few bytes past its input: a buffer of its own, with room for them.
    if (av_new_packet(packet, int(h.bytes)) != 0) return false;
    std::memcpy(packet->data, &data[at], h.bytes);
    at += h.bytes;
    const int sent = avcodec_send_packet(codec, packet);
    av_packet_unref(packet);
    if (sent != 0) return true;  // a damaged frame or the info frame: on to the next one
    while (avcodec_receive_frame(codec, frame) == 0) {
      const auto* left = reinterpret_cast<const float*>(frame->extended_data[0]);
      const auto* right = frame->extended_data[1] ? reinterpret_cast<const float*>(frame->extended_data[1]) : left;
      if (frame->format == AV_SAMPLE_FMT_FLTP)
        for (int i = 0; i < frame->nb_samples; ++i) {
          out.push_back(left[i]);
          out.push_back(right[i]);
        }
      av_frame_unref(frame);
    }
    return true;
  }
};

MusicFile::MusicFile() : impl_(std::make_unique<Impl>()) {}
MusicFile::~MusicFile() = default;

bool MusicFile::Open(const std::wstring& path) {
  std::ifstream file(std::filesystem::path(path), std::ios::binary);
  impl_->data.assign(std::istreambuf_iterator<char>(file), {});
  impl_->end = impl_->data.size();
  if (impl_->end < 12) return false;
  if (std::memcmp(impl_->data.data(), "RIFF", 4) == 0) return impl_->OpenWav();
  return impl_->OpenMp3();
}
uint32_t MusicFile::rate() const { return impl_->rate; }
uint32_t MusicFile::DurationMs() const { return impl_->rate ? uint32_t(impl_->frames * 1000 / impl_->rate) : 0; }
bool MusicFile::Read(std::vector<float>& out) { return impl_->wav ? impl_->ReadWav(out) : impl_->ReadMp3(out); }

}  // namespace nhl::app
