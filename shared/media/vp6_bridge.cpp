// Host decoding of the game's VP6 movies.
//
// The recompiled VP6 decoder reconstructs blocks wrongly (its VMX128 float IDCT clamps whole
// columns to zero: green and black stripes, documentation/archive/vp6-fork-investigation.md). So
// the game's decoder objects never decode: the hooks in shared/media/vp6_hooks.cpp hand every
// compressed picture to libavcodec here and write the result into the picture the game shows.
//
// Each guest decoder has a libavcodec context of its own, so movies that play at the same time,
// movies opened ahead of their use, replays of a file and movies out of .big archives all work the
// same way: the data is what the game read, no file is opened here. A movie's mask is one more
// decoder of the same kind.
//
// Orientation: the container holds plain VP6, whose rows are coded bottom-up (libavcodec turns them
// for AV_CODEC_ID_VP6; only Flash's VP6F is top-down). The game keeps the coded order in its
// textures, so rows are turned back on the way out.
//
// NHL_VP6_DUMP=<dir>: writes pictures 0 and 15 of every decoder, read back from guest memory
// (many movies fade in from black, so the first one alone proves little).

#include "shared/media/vp6_bridge.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/logging.h>
#include <rex/runtime.h>

#include "offline/mods/mods.h"
#include "shared/frontend/branding.h"
#include "shared/media/broadcast_wipe.h"

#if defined(_WIN32) || defined(__linux__)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "shared/media/broadcast_caption.h"
#endif

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/error.h"
#include "libavutil/frame.h"
}

namespace {

using nhl::vp6::Planes;
using nhl::vp6::Size;
using nhl::vp6::Stream;
using Clock = std::chrono::steady_clock;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

// ---- RinkSide's replay wipes ------------------------------------------------------------------

std::mutex recap_mutex;
std::string recap_lines;
int64_t recap_until = 0;
std::atomic<int64_t> wipe_until{0};

struct Wipe {
  const char* path;
  unsigned bytes, frames, width, height;
};

// The first compressed picture of a movie file: what a decoder is given first when it plays.
std::vector<uint8_t> FirstPicture(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  uint8_t head[8];
  while (in.read(reinterpret_cast<char*>(head), sizeof(head))) {
    const uint32_t size = head[4] | head[5] << 8 | head[6] << 16 | uint32_t(head[7]) << 24;
    if (size < sizeof(head) || size > (16u << 20)) break;
    if (!std::memcmp(head, "MV0K", 4)) {
      std::vector<uint8_t> picture(size - sizeof(head));
      if (in.read(reinterpret_cast<char*>(picture.data()), std::streamsize(picture.size()))) return picture;
      break;
    }
    in.seekg(size - sizeof(head), std::ios::cur);
  }
  return {};
}

// Match the Classic pack, including its alpha track and movie length. Other movies and user
// replacements show their own pictures. A decoder knows no file name, so the movie is recognised by
// its first picture.
const Wipe* ClassicWipe(const uint8_t* chunk, uint32_t bytes) {
  static constexpr Wipe movies[] = {
      {"rendering/transition/transition_eas.vp6", 2636704, 50, 1024, 512},
      {"rendering/transition/transition_replayin.vp6", 2400836, 45, 1024, 512},
      {"rendering/transition/transition_replayout.vp6", 1435884, 27, 1024, 512},
      {"fe/movies/ntsc/replaywipe.vp6", 4986052, 51, 1280, 720},
  };
  static const std::vector<std::pair<const Wipe*, std::vector<uint8_t>>> known = [] {
    std::vector<std::pair<const Wipe*, std::vector<uint8_t>>> found;
    const auto* runtime = rex::Runtime::instance();
    if (!runtime || !nhl::branding::NativeMenuThemeEnabled()) return found;
    for (const auto& movie : movies) {
      if (nhl::mods::Provides(movie.path)) continue;
      for (const char* tree : {"_mods", "_compiled"}) {
        const auto file = runtime->game_data_root() / tree / movie.path;
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        if (ec) continue;
        // The first tree that has the file is the one the game reads.
        if (size == movie.bytes)
          if (auto picture = FirstPicture(file); !picture.empty()) found.emplace_back(&movie, std::move(picture));
        break;
      }
    }
    return found;
  }();
  for (const auto& [movie, picture] : known)
    if (picture.size() == bytes && !std::memcmp(picture.data(), chunk, bytes)) return movie;
  return nullptr;
}

rinkside::wipe::Caption MakeCaption([[maybe_unused]] std::string_view lines, [[maybe_unused]] uint32_t w,
                                    [[maybe_unused]] uint32_t h) {
#if defined(_WIN32) || defined(__linux__)
  return rinkside::wipe::MakeCaption(lines, int(w), int(h));
#else
  return {};  // its text is drawn with GDI
#endif
}

// ---- Decoders ---------------------------------------------------------------------------------

struct FreeContext {
  void operator()(AVCodecContext* context) const { avcodec_free_context(&context); }
};
struct FreeFrame {
  void operator()(AVFrame* frame) const { av_frame_free(&frame); }
};
struct FreePacket {
  void operator()(AVPacket* packet) const { av_packet_free(&packet); }
};

// Only the movie's own decode thread works on it, between Open and Close.
struct Decoder {
  unsigned number = 0;  // names it in the log and in dumped files
  Stream stream = Stream::kColor;
  Size size;            // as the game set it up, then as the pictures are
  std::unique_ptr<AVCodecContext, FreeContext> context;
  std::unique_ptr<AVFrame, FreeFrame> picture;  // the last good one, null before the first
  uint32_t movie = 0;
  uint32_t last_index = 0;
  uint32_t given = 0;      // compressed pictures since the playback began
  uint32_t published = 0;
  uint32_t frames = 0, failures = 0;
  const Wipe* wipe = nullptr;
  unsigned wipe_frame = 0;
  rinkside::wipe::Caption caption;
};

std::mutex decoders_mutex;

// Never destroyed: a movie may still be playing while the process exits.
std::unordered_map<uint32_t, std::shared_ptr<Decoder>>& Decoders() {
  static auto* decoders = new std::unordered_map<uint32_t, std::shared_ptr<Decoder>>;
  return *decoders;
}

const char* Name(Stream stream) { return stream == Stream::kAlpha ? "alpha" : "color"; }

std::shared_ptr<Decoder> Find(uint32_t guest) {
  std::lock_guard lock(decoders_mutex);
  const auto it = Decoders().find(guest);
  return it == Decoders().end() ? nullptr : it->second;
}

std::shared_ptr<Decoder> Create(uint32_t guest, Stream stream, Size size) {
  static std::atomic<unsigned> count{0};
  auto decoder = std::make_shared<Decoder>();
  decoder->number = ++count;
  decoder->stream = stream;
  decoder->size = size;
  std::lock_guard lock(decoders_mutex);
  Decoders()[guest] = decoder;
  return decoder;
}

std::string ErrorText(int error) {
  char text[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(error, text, sizeof(text));
  return text;
}

std::unique_ptr<AVCodecContext, FreeContext> NewContext() {
  const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_VP6);
  if (!codec) {
    REXLOG_ERROR("[vp6] libavcodec was built without its VP6 decoder: movies stay black");
    return nullptr;
  }
  std::unique_ptr<AVCodecContext, FreeContext> context(avcodec_alloc_context3(codec));
  if (!context) return nullptr;
  context->thread_count = 1;  // one picture in, that picture out
  if (const int error = avcodec_open2(context.get(), codec, nullptr); error < 0) {
    REXLOG_ERROR("[vp6] the VP6 decoder did not open: {}", ErrorText(error));
    return nullptr;
  }
  return context;
}

// The picture this chunk decodes to, or why there is none.
std::unique_ptr<AVFrame, FreeFrame> DecodeChunk(Decoder& decoder, const uint8_t* chunk, uint32_t bytes,
                                                std::string& why) {
  // Empty data would tell libavcodec that the stream has ended.
  if (!bytes) {
    why = "empty chunk";
    return nullptr;
  }
  const bool key = !(chunk[0] & 0x80);
  if (!decoder.context) {
    if (!key) {
      why = "no key frame yet";
      return nullptr;
    }
    decoder.context = NewContext();
    if (!decoder.context) {
      why = "no host context";
      return nullptr;
    }
  }
  std::unique_ptr<AVPacket, FreePacket> packet(av_packet_alloc());
  std::unique_ptr<AVFrame, FreeFrame> frame(av_frame_alloc());
  // A copy: the bit reader runs past the end of its data, into padding only a packet has.
  if (!packet || !frame || av_new_packet(packet.get(), int(bytes)) < 0) {
    why = "out of memory";
    return nullptr;
  }
  std::memcpy(packet->data, chunk, bytes);
  if (key) packet->flags |= AV_PKT_FLAG_KEY;
  int error = avcodec_send_packet(decoder.context.get(), packet.get());
  if (error >= 0) error = avcodec_receive_frame(decoder.context.get(), frame.get());
  if (error < 0) {
    why = ErrorText(error);
    return nullptr;
  }
  if (frame->format != AV_PIX_FMT_YUV420P) {
    why = "not a 4:2:0 picture";
    return nullptr;
  }
  return frame;
}

// ---- Pictures into guest memory ---------------------------------------------------------------

// One plane, from top-down host rows. `value` fills it when there is no source.
void WritePlane(uint8_t* to, uint32_t pitch, const uint8_t* from, int from_pitch, uint32_t width, uint32_t height,
                bool top_down, uint8_t value) {
  if (!to) return;
  const uint32_t columns = std::min(width, pitch);
  for (uint32_t row = 0; row < height; ++row) {
    uint8_t* line = to + size_t(top_down ? row : height - 1 - row) * pitch;
    if (from)
      std::memcpy(line, from + ptrdiff_t(row) * from_pitch, columns);
    else
      std::memset(line, value, columns);
  }
}

void WriteWipe(Decoder& decoder, const Planes& to) {
  const Wipe& clip = *decoder.wipe;
  const unsigned frame = decoder.wipe_frame++ % clip.frames;
  // A short lease restores native captions even if playback is skipped.
  wipe_until = frame + 2 < clip.frames ? NowMs() + 100 : 0;
  // Allow the overlay to catch up while the shutters open. Once chosen, keep the title steady even
  // if the native card fades or changes.
  if (!frame) decoder.caption = {};
  if (frame * 4 < clip.frames && decoder.caption.alpha.empty()) {
    std::string lines;
    {
      std::lock_guard lock(recap_mutex);
      if (NowMs() < recap_until) lines = recap_lines;
    }
    if (!lines.empty()) decoder.caption = MakeCaption(lines, clip.width, clip.height);
  }
  rinkside::wipe::Draw(to.y, to.u, to.v, int(clip.width), int(clip.height), int(to.y_pitch), int(to.u_pitch),
                       float(frame) / (clip.frames - 1), decoder.caption.alpha.empty() ? nullptr : &decoder.caption);
}

// ---- NHL_VP6_DUMP -----------------------------------------------------------------------------

const std::filesystem::path& DumpFolder() {
  static const std::filesystem::path folder = [] {
    const char* e = std::getenv("NHL_VP6_DUMP");
    std::filesystem::path path = e ? e : "";
    std::error_code ec;
    if (!path.empty()) std::filesystem::create_directories(path, ec);
    return path;
  }();
  return folder;
}

void Dump(const Decoder& decoder, const Planes& from) {
  const auto [w, h] = decoder.size;
  const auto row = [&](uint32_t r, uint32_t height) { return size_t(from.top_down ? r : height - 1 - r); };
  const std::string stem = "vp6_" + std::to_string(decoder.number) + "_p" + std::to_string(decoder.published);
  const std::string size = std::to_string(w) + " " + std::to_string(h) + "\n255\n";
  const auto save = [&](const std::string& name, const std::string& head, const std::vector<uint8_t>& pixels) {
    std::ofstream out(DumpFolder() / name, std::ios::binary);
    out << head << size;
    out.write(reinterpret_cast<const char*>(pixels.data()), std::streamsize(pixels.size()));
    REXLOG_INFO("[vp6] dumped {}{}", name, out ? "" : " (write failed)");
  };
  std::vector<uint8_t> luma(size_t(w) * h);
  for (uint32_t y = 0; y < h; ++y)
    std::memcpy(luma.data() + size_t(y) * w, from.y + row(y, h) * from.y_pitch, std::min(w, from.y_pitch));
  save(stem + (decoder.stream == Stream::kAlpha ? "_alpha.pgm" : "_y.pgm"), "P5\n", luma);
  if (decoder.stream == Stream::kAlpha || !from.u || !from.v) return;
  std::vector<uint8_t> rgb(luma.size() * 3);
  const auto clip = [](int value) { return uint8_t(std::clamp(value >> 8, 0, 255)); };
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* u = from.u + row(std::min(y / 2, h / 2 - 1), h / 2) * from.u_pitch;
    const uint8_t* v = from.v + row(std::min(y / 2, h / 2 - 1), h / 2) * from.v_pitch;
    for (uint32_t x = 0; x < w; ++x) {
      const size_t at = size_t(y) * w + x;
      const int c = 298 * (luma[at] - 16) + 128, d = u[x / 2] - 128, e = v[x / 2] - 128;  // BT.601
      rgb[at * 3 + 0] = clip(c + 409 * e);
      rgb[at * 3 + 1] = clip(c - 100 * d - 208 * e);
      rgb[at * 3 + 2] = clip(c + 516 * d);
    }
  }
  save(stem + "_color.ppm", "P6\n", rgb);
}

}  // namespace

namespace nhl::vp6 {

void Open(uint32_t guest, Stream stream, Size size) {
  Close(guest);  // the address is in use again and its teardown was never seen
  Create(guest, stream, size);
}

Size Decode(uint32_t guest, Stream stream, uint32_t movie, const uint8_t* chunk, uint32_t bytes, uint32_t index) {
  auto decoder = Find(guest);
  if (!decoder) decoder = Create(guest, stream, {});
  decoder->movie = movie;
  // Picture numbers start again when the game plays the movie, or another one, through a decoder it
  // kept: nothing of the previous playback may be predicted from or shown.
  if (decoder->given && index <= decoder->last_index) {
    decoder->context.reset();
    decoder->picture.reset();
    decoder->given = 0;
  }
  decoder->last_index = index;

  // A looping movie comes round to its first picture with the numbers still counting up.
  if (stream == Stream::kColor && bytes && !(chunk[0] & 0x80)) {
    if (const Wipe* wipe = ClassicWipe(chunk, bytes)) {
      decoder->wipe = wipe;
      decoder->wipe_frame = 0;
    } else if (!decoder->given || (decoder->wipe && decoder->wipe_frame >= decoder->wipe->frames)) {
      decoder->wipe = nullptr;
    }
  }
  ++decoder->given;

  std::string why;
  if (auto picture = DecodeChunk(*decoder, chunk, bytes, why)) {
    decoder->size = {uint32_t(picture->width), uint32_t(picture->height)};
    decoder->picture = std::move(picture);
    ++decoder->frames;
  } else if (++decoder->failures <= 5) {
    REXLOG_WARN("[vp6] {} #{} picture {} ({} bytes, starts {:02X}) not decoded: {}; {} shown", Name(stream),
                decoder->number, index, bytes, bytes ? chunk[0] : 0, why,
                decoder->picture ? "the last good one is" : "black is");
  }
  return decoder->size;
}

void Publish(uint32_t guest, const Planes& to) {
  const auto decoder = Find(guest);
  if (!decoder) return;
  const auto [w, h] = decoder->size;
  if (!decoder->published) {
    REXLOG_INFO("[vp6] {} #{} first picture: decoder={:08X} movie={:08X} {}x{} layout={} pitch={}/{}/{} context={}{}",
                Name(decoder->stream), decoder->number, guest, decoder->movie, w, h, to.layout, to.y_pitch,
                to.u_pitch, to.v_pitch, decoder->context ? "yes" : "no", decoder->wipe ? " (RinkSide wipe)" : "");
  }
  if (decoder->published < 8 && !DumpFolder().empty()) {
    // The guest's memory starts at a multiple of 4 GB: the low half is the guest address.
    const auto guest_address = [](const uint8_t* p) { return uint32_t(reinterpret_cast<uintptr_t>(p)); };
    REXLOG_INFO("[vp6] {} #{} picture {} goes to {:08X}/{:08X}/{:08X}", Name(decoder->stream), decoder->number,
                decoder->published, guest_address(to.y), guest_address(to.u), guest_address(to.v));
  }
  if (to.y) {
    const Wipe* wipe = decoder->wipe;
    if (wipe && w == wipe->width && h == wipe->height && to.u && to.v && to.y_pitch >= w && to.u_pitch >= w / 2 &&
        to.u_pitch == to.v_pitch) {
      WriteWipe(*decoder, to);
    } else {
      const AVFrame* from = decoder->picture.get();
      const auto plane = [&](int i) { return from ? from->data[i] : nullptr; };
      const auto pitch = [&](int i) { return from ? from->linesize[i] : 0; };
      const bool alpha = decoder->stream == Stream::kAlpha;
      WritePlane(to.y, to.y_pitch, plane(0), pitch(0), w, h, to.top_down, alpha ? 0 : 16);
      WritePlane(to.u, to.u_pitch, plane(1), pitch(1), w / 2, h / 2, to.top_down, 128);
      WritePlane(to.v, to.v_pitch, plane(2), pitch(2), w / 2, h / 2, to.top_down, 128);
    }
    if ((decoder->published == 0 || decoder->published == 15) && !DumpFolder().empty()) Dump(*decoder, to);
  }
  ++decoder->published;
}

void Close(uint32_t guest) {
  std::shared_ptr<Decoder> decoder;
  {
    std::lock_guard lock(decoders_mutex);
    const auto it = Decoders().find(guest);
    if (it == Decoders().end()) return;
    decoder = std::move(it->second);
    Decoders().erase(it);
  }
  if (decoder->wipe) wipe_until = 0;
  REXLOG_INFO("[vp6] {} #{} closed: decoder={:08X} decoded={} failed={} published={}", Name(decoder->stream),
              decoder->number, guest, decoder->frames, decoder->failures, decoder->published);
}

}  // namespace nhl::vp6

void BroadcastRecap(std::string_view lines) {
  std::lock_guard lock(recap_mutex);
  recap_lines.assign(lines);
  recap_until = NowMs() + 120;
}

bool BroadcastWipeActive() { return NowMs() < wipe_until.load(std::memory_order_relaxed); }
