// Sharp text above 720p.
//
// The game draws text with RenderWare's rw::graphics::font: Bitstream's FontFusion turns the
// outlines of the TrueType fonts (fe/ion/fonts) into 8-bit coverage bitmaps at the size they have
// on a 720p screen, a glyph cache packs them into linear k_8 pages (512x256 for the menus and the
// score bug), and each glyph is a quad cut from a page. Drawn at 2x, that bitmap was magnified.
//
// Here the pages are made N times as large, and every glyph is drawn a second time by the same
// FontFusion with an N times larger matrix, into the same cell. Everything the game knows stays at
// 720p size: a page object still answers 512x256, so packing, eviction, metrics, layout and the
// quads' texture coordinates (cell / page size) do not change.
//
//   sub_82774FD0  page constructor (this, width, height, format)
//   sub_827704F8  FusionRasterizer: draw a glyph -> {raster, width, height, left, top, advance}
//   sub_82775198  page: write an image at (x, y); runs later, on the render thread
//   sub_827752F8  page: clear

#include "shared/frontend/hires_text.h"

#include "generated/default/nhllegacy_init.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <rex/hook.h>
#include <rex/logging.h>
#include <string>
#include <unordered_map>
#include <vector>

REX_EXTERN(__imp__sub_82774FD0);
REX_EXTERN(__imp__sub_827704F8);
REX_EXTERN(__imp__sub_82775198);
REX_EXTERN(__imp__sub_827752F8);
REX_EXTERN(__imp__sub_8284CBD8);

namespace nhl::hires_text {
namespace {

constexpr uint32_t kPageVtable = 0x83B3A924;
constexpr uint32_t kPageName = 0x823A4118;    // "rwfont_rna"
constexpr uint32_t kDevice = 0x83D94774;      // the font renderer's device
constexpr uint32_t kLockTimeout = 0x823221A4;  // what the game's lock calls pass
constexpr uint32_t kFormatK8 = 0x41000008;     // the pages' format, 18 once in the object
constexpr int kMaxScale = 4;
constexpr size_t kMaxWaiting = 2048;

int g_scale = 1;

// A glyph drawn N times larger, waiting for its image to be written to a page.
struct Glyph {
  int width = 0, height = 0;  // of the cell: N times the image with its empty last row and column
  std::vector<uint8_t> pixels;
};
std::mutex g_mutex;
std::unordered_map<uint32_t, Glyph> g_glyphs;                  // by the game's image
std::unordered_map<uint32_t, std::vector<uint8_t>> g_shadows;  // NHL_TEXT_DUMP: the pages' contents
std::unordered_map<uint32_t, bool> g_pages;                    // pages made N times as large
std::atomic<uint32_t> g_drawn{0}, g_cut{0}, g_plain{0};
std::atomic<uint64_t> g_micros{0};  // spent on the second draws

// The matrix the game last gave FontFusion on this thread, before that call normalises it.
thread_local bool t_take_matrix = false;
thread_local int32_t t_matrix[4];

uint8_t* Host(uint8_t* base, uint32_t a) { return base + a + REX_PHYS_HOST_OFFSET(a); }

const char* DumpDir() {
  static const char* dir = [] {
    const char* v = std::getenv("NHL_TEXT_DUMP");
    return v && *v ? v : nullptr;
  }();
  return dir;
}

bool IsLarge(uint32_t page) {
  std::lock_guard lock(g_mutex);
  const auto it = g_pages.find(page);
  return it != g_pages.end() && it->second;
}

// object->vtable[slot](object, ...) with r4.. set by the caller.
void CallSlot(PPCContext& ctx, uint8_t* base, uint32_t object, uint32_t slot) {
  ctx.r3.u64 = object;
  const uint32_t fn = REX_LOAD_U32(REX_LOAD_U32(object) + slot);
  REX_CALL_INDIRECT_FUNC(fn);
}

// Locks a page as the game does and hands its first row and pitch to `write`.
template <typename Write>
void WithPage(PPCContext& parent, uint8_t* base, uint32_t page, Write&& write) {
  rex::CallFrame call(parent);
  PPCContext& ctx = call.ctx;
  ctx.r1.u32 -= 0xC0;
  const uint32_t locked = ctx.r1.u32 + 0x50;
  const uint32_t raster = REX_LOAD_U32(page + 4), device = REX_LOAD_U32(kDevice);
  ctx.r4.u64 = device;
  ctx.r5.u64 = ctx.r6.u64 = ctx.r7.u64 = 0;
  ctx.r8.u64 = 6;
  CallSlot(ctx, base, raster, 24);  // its surface
  const uint32_t surface = ctx.r3.u32;
  REX_STORE_U32(locked, 0);
  ctx.r4.u64 = locked;
  ctx.r5.u64 = 0;
  CallSlot(ctx, base, surface, 28);  // lock
  const uint32_t bits = ctx.r3.u32, pitch = REX_LOAD_U32(locked);
  if (bits) write(Host(base, bits), pitch);
  ctx.r4.u64 = bits;
  CallSlot(ctx, base, surface, 40);  // unlock
  ctx.r4.u64 = device;
  ctx.r5.u64 = surface;
  CallSlot(ctx, base, raster, 28);  // release the surface
}

// Draws the glyph the game just drew once more, N times larger, into a cell N times the image's.
void DrawLarge(PPCContext& parent, uint8_t* base, uint32_t rasterizer, uint32_t code, uint32_t image) {
  const auto start = std::chrono::steady_clock::now();
  const int n = g_scale;
  const uint32_t state = REX_LOAD_U32(rasterizer + 36);
  const int width = REX_LOAD_U32(image + 4), height = REX_LOAD_U32(image + 8);
  const int left = REX_LOAD_U32(image + 12), top = REX_LOAD_U32(image + 16);
  rex::CallFrame call(parent);
  PPCContext& ctx = call.ctx;
  ctx.r1.u32 -= 0xC0;
  const uint32_t error = ctx.r1.u32 + 0x50, matrix = ctx.r1.u32 + 0x60;
  REX_STORE_U32(error, 0);
  for (int i = 0; i < 4; ++i) REX_STORE_U32(matrix + i * 4, uint32_t(t_matrix[i] * n));
  ctx.r3.u64 = state;
  ctx.r4.u64 = REX_LOAD_U32(rasterizer + 16);
  ctx.r5.u64 = REX_LOAD_U32(rasterizer + 20);
  ctx.r6.u64 = matrix;
  ctx.r7.u64 = error;
  __imp__sub_8284CBD8(ctx, base);  // set the matrix
  ctx.r3.u64 = state;
  ctx.r4.u64 = code;
  ctx.r5.u64 = ctx.r6.u64 = 0;
  ctx.r7.u64 = REX_LOAD_U8(rasterizer + 62);
  ctx.r8.u64 = REX_LOAD_U16(rasterizer + 60);
  ctx.r9.u64 = error;
  sub_8284E588(ctx, base);  // draw
  const uint32_t from = REX_LOAD_U32(state + 280);
  if (from && !REX_LOAD_U32(error)) {
    const int w = REX_LOAD_U32(state + 268), h = REX_LOAD_U32(state + 272), row = REX_LOAD_U32(state + 276);
    // The bitmap's corner from the baseline origin, in pixels: rounded as the game does.
    const int big_top = (int32_t(REX_LOAD_U32(state + 224)) + 32) >> 6;
    const int big_left = (int32_t(REX_LOAD_U32(state + 228)) + 32) >> 6;
    Glyph g;
    g.width = (width + 1) * n;
    g.height = (height + 1) * n;
    g.pixels.assign(size_t(g.width) * g.height, 0);
    const int dx = big_left - left * n, dy = top * n - big_top;
    const uint8_t* src = Host(base, from);
    bool cut = false;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const uint8_t v = src[y * row + x];
        if (!v) continue;
        if (x + dx < 0 || y + dy < 0 || x + dx >= g.width || y + dy >= g.height) {
          cut = true;
          continue;
        }
        g.pixels[size_t(y + dy) * g.width + x + dx] = v;
      }
    if (cut) ++g_cut;
    if (cut && DumpDir())
      REXLOG_INFO("[hires-text] cut: U+{:04X} cell {}x{} glyph {}x{} at {},{}", code, g.width, g.height, w, h, dx, dy);
    const uint32_t drawn = ++g_drawn;
    if (drawn == 1 || drawn % 500 == 0)
      REXLOG_INFO("[hires-text] {} glyphs drawn {}x in {} ms, {} touch their cell's edge, {} enlarged instead", drawn, n,
                  g_micros.load() / 1000, g_cut.load(), g_plain.load());
    std::lock_guard lock(g_mutex);
    // The game may draw one and never use it. Without its large drawing one is enlarged.
    if (g_glyphs.size() >= kMaxWaiting) g_glyphs.clear();
    g_glyphs[image] = std::move(g);
    if (drawn % 500 == 0) REXLOG_INFO("[hires-text] {} waiting for their page, {} large pages", g_glyphs.size(), g_pages.size());
  }
  ctx.r3.u64 = state;
  ctx.r4.u64 = error;
  sub_8284D338(ctx, base);  // give the bitmap back
  g_micros += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
}

// The page as a picture (PGM), for looking at it.
void Dump(uint32_t page, int page_w, int page_h, const Glyph& g, int x, int y) {
  std::lock_guard lock(g_mutex);
  auto& shadow = g_shadows[page];
  shadow.resize(size_t(page_w) * page_h);
  for (int r = 0; r < g.height && y + r < page_h; ++r)
    for (int c = 0; c < g.width && x + c < page_w; ++c)
      shadow[size_t(y + r) * page_w + x + c] = g.pixels[size_t(r) * g.width + c];
  char name[32];
  std::snprintf(name, sizeof name, "/page_%08X.pgm", page);
  if (std::FILE* f = std::fopen((std::string(DumpDir()) + name).c_str(), "wb")) {
    std::fprintf(f, "P5 %d %d 255\n", page_w, page_h);
    std::fwrite(shadow.data(), 1, shadow.size(), f);
    std::fclose(f);
  }
}

// The game's own image as a cell, each pixel N x N times.
Glyph Enlarged(uint8_t* base, uint32_t image, int n) {
  const uint32_t raster = REX_LOAD_U32(image);
  const uint8_t* src = Host(base, REX_LOAD_U32(raster + 32));
  const int w = REX_LOAD_U32(image + 4) + 1, h = REX_LOAD_U32(image + 8) + 1;
  Glyph g{w * n, h * n, {}};
  g.pixels.resize(size_t(g.width) * g.height);
  for (int y = 0; y < g.height; ++y)
    for (int x = 0; x < g.width; ++x) g.pixels[size_t(y) * g.width + x] = src[(y / n) * w + x / n];
  return g;
}

}  // namespace

void SetScale(int scale) {
  if (const char* v = std::getenv("NHL_TEXT_SCALE"); v && *v) scale = std::atoi(v);
  g_scale = std::clamp(scale, 1, kMaxScale);
  REXLOG_INFO("[hires-text] glyphs drawn at {}x", g_scale);
}

}  // namespace nhl::hires_text

using namespace nhl::hires_text;

REX_HOOK_RAW(sub_82774FD0) {
  const uint32_t page = ctx.r3.u32, w = ctx.r4.u32, h = ctx.r5.u32, format = ctx.r6.u32;
  {
    std::lock_guard lock(g_mutex);
    g_pages.erase(page);  // the memory of a page that is gone
    g_shadows.erase(page);
  }
  const auto pow2 = [](uint32_t v) { return v && !(v & (v - 1)); };
  // The original rounds other sizes up; none of the game's pages has one.
  if (g_scale == 1 || format != kFormatK8 || !pow2(w) || !pow2(h) || w < 256) {
    __imp__sub_82774FD0(ctx, base);
    if (DumpDir()) REXLOG_INFO("[hires-text] page {:08X}: {}x{} format {:08X}, as the game makes it", page, w, h, format);
    return;
  }
  rex::CallFrame call(ctx);
  call.ctx.r1.u32 -= 0x100;
  PPCContext& c = call.ctx;
  c.r3.u64 = 56;
  c.r4.u64 = kPageName;
  c.r5.u64 = 0;
  c.r6.u64 = 1;
  c.r7.u64 = 4;
  sub_82674560(c, base);
  const uint32_t raster = c.r3.u32;
  if (!raster) return __imp__sub_82774FD0(ctx, base);
  sub_8272AE98(c, base);
  const uint32_t frame = c.r1.u32;
  REX_STORE_U32(frame + 84, 1);
  REX_STORE_U32(frame + 92, 3);
  REX_STORE_U32(frame + 100, 0);
  REX_STORE_U32(frame + 108, kPageName);
  c.r4.u64 = REX_LOAD_U32(kDevice);
  c.r5.u64 = 1;
  c.r6.u64 = w * g_scale;
  c.r7.u64 = h * g_scale;
  c.r8.u64 = 1;
  c.r9.u64 = 18;
  c.r10.u64 = 1;
  CallSlot(c, base, raster, 16);  // create
  if (!c.r3.u32) {
    REXLOG_WARN("[hires-text] no memory for a {}x{} page; this one stays at {}x{}", w * g_scale, h * g_scale, w, h);
    return __imp__sub_82774FD0(ctx, base);
  }
  CallSlot(c, base, raster, 4);  // add a reference
  REX_STORE_U32(page + 0, kPageVtable);
  REX_STORE_U32(page + 4, raster);
  REX_STORE_U32(page + 8, w);
  REX_STORE_U32(page + 12, h);
  REX_STORE_U32(page + 16, 18);
  ctx.r3.u64 = page;
  std::lock_guard lock(g_mutex);
  g_pages[page] = true;
  REXLOG_INFO("[hires-text] page {:08X}: {}x{} for the game's {}x{}", page, w * g_scale, h * g_scale, w, h);
}

REX_HOOK_RAW(sub_8284CBD8) {
  if (t_take_matrix)
    for (int i = 0; i < 4; ++i) t_matrix[i] = int32_t(REX_LOAD_U32(ctx.r6.u32 + i * 4));
  __imp__sub_8284CBD8(ctx, base);
}

REX_HOOK_RAW(sub_827704F8) {
  if (g_scale == 1) return __imp__sub_827704F8(ctx, base);
  const uint32_t rasterizer = ctx.r3.u32, code = ctx.r4.u32 & 0xFFFF, kind = ctx.r8.u32;
  const uint32_t lock = rasterizer + 64;
  // Hold the rasterizer over both draws: another thread would change its matrix in between.
  {
    rex::CallFrame call(ctx);
    call.ctx.r1.u32 -= 0x70;
    call.ctx.r3.u64 = lock;
    call.ctx.r4.u64 = kLockTimeout;
    sub_82670E38(call.ctx, base);
  }
  t_take_matrix = true;
  __imp__sub_827704F8(ctx, base);
  t_take_matrix = false;
  const uint32_t image = ctx.r3.u32;
  if (image && REX_LOAD_U32(kind) == 1) {
    {
      std::lock_guard guard(g_mutex);
      g_glyphs.erase(image);
    }
    if (REX_LOAD_U32(image) && REX_LOAD_U32(REX_LOAD_U32(image)) == 0x1D000108)
      DrawLarge(ctx, base, rasterizer, code, image);
  }
  rex::CallFrame call(ctx);
  call.ctx.r1.u32 -= 0x70;
  REX_STORE_U32(lock + 32, REX_LOAD_U32(lock + 32) - 1);
  call.ctx.r3.u64 = lock;
  __imp__RtlLeaveCriticalSection(call.ctx, base);
}

REX_HOOK_RAW(sub_82775198) {
  const uint32_t page = ctx.r3.u32, image = ctx.r4.u32, x = ctx.r5.u32, y = ctx.r6.u32;
  if (!IsLarge(page)) {
    if (DumpDir() && REX_LOAD_U32(page + 16) == 18 && REX_LOAD_U32(REX_LOAD_U32(image)) == 0x1D000108)
      Dump(page, REX_LOAD_U32(page + 8), REX_LOAD_U32(page + 12), Enlarged(base, image, 1), x, y);
    return __imp__sub_82775198(ctx, base);
  }
  Glyph g;
  {
    std::lock_guard lock(g_mutex);
    if (const auto it = g_glyphs.find(image); it != g_glyphs.end()) {
      g = std::move(it->second);
      g_glyphs.erase(it);
    }
  }
  const int n = g_scale;
  if (g.pixels.empty()) {
    ++g_plain;
    g = Enlarged(base, image, n);
  }
  const int page_w = REX_LOAD_U32(page + 8) * n, page_h = REX_LOAD_U32(page + 12) * n;
  WithPage(ctx, base, page, [&](uint8_t* bits, uint32_t pitch) {
    const int cols = std::min<int>(g.width, page_w - int(x) * n);
    for (int r = 0; r < g.height && int(y) * n + r < page_h && cols > 0; ++r)
      std::memcpy(bits + size_t(int(y) * n + r) * pitch + x * n, g.pixels.data() + size_t(r) * g.width, cols);
  });
  if (DumpDir()) Dump(page, page_w, page_h, g, x * n, y * n);
}

REX_HOOK_RAW(sub_827752F8) {
  const uint32_t page = ctx.r3.u32;
  if (!IsLarge(page)) return __imp__sub_827752F8(ctx, base);
  const uint32_t rows = REX_LOAD_U32(page + 12) * g_scale;
  WithPage(ctx, base, page, [&](uint8_t* bits, uint32_t pitch) { std::memset(bits, 0, size_t(rows) * pitch); });
}
