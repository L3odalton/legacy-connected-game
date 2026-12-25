// Xbox and PlayStation button pictures (see ps_buttons.h).
//
// The menus draw every button prompt from one set of icon movies, named the PlayStation way
// (fe/ion/external/cafe/artassets/icons: x, c, s, t, l1, r2, str, ...), which import the
// platform's pictures from fe/ion/external/ion_sports07/platform/proxy/art (a, b, x, y, lb, rt,
// start, select, hud, l3, las_*, ras_*, dpad_*, controllers). The Xbox 360 game only ships Xbox
// pictures there. Each archive is served redrawn (shared/frontend/branding_assets.cpp
// ControllerButton) so that its Xbox and its PlayStation version differ in nothing but the
// texels. The same goes for the pads on the side select and line-up screens and for the large
// controller picture.
//
// A loaded picture can therefore be exchanged where it is. The game copies a menu texture's texels
// out of the archive into GPU memory and hands them to Direct3D (sub_82748A20: r3 = the "XPR2" data,
// returns the texture; its address is in the fetch constant at +32), and frees both with the
// raster that holds the texture (sub_8272BAD0: r3 = the raster, the texture at +52). Between the two the texture is in g_live. When the kind of pad changes, the other
// version's texels are written over the ones there; the write is seen by the GPU cache like any
// other of the game's. No movie is loaded again, no script runs, nothing else in the game changes.
//
// Which pad: PadChoice (pad_choice.h), asked 40 times a second on a thread of its own.

#include "shared/input/ps_buttons.h"

#include "generated/default/nhllegacy_init.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/hook.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>

#include "offline/mods/mods.h"
#include "shared/diagnostics/dev_pad.h"
#include "shared/frontend/branding.h"
#include "shared/input/pad_choice.h"
#include "shared/input/pad_tuning.h"
#include "shared/renderer/core/nhl_settings.h"

REX_EXTERN(__imp__sub_82748A20);
REX_EXTERN(__imp__sub_8272BAD0);

namespace nhl::ps_buttons {
namespace {

using Texels = std::vector<uint8_t>;

// A texture of a served archive: the same one with Xbox and with PlayStation texels.
struct Picture {
  std::string name;
  Texels texels[2];
};
struct Live {
  const Picture *picture;
  uint32_t address;
  bool playstation;
};

std::mutex g_mutex;  // everything below, and the texels of the live textures
std::vector<std::unique_ptr<Picture>> g_pictures;
std::unordered_map<uint32_t, Live> g_live;  // by the game's texture
std::atomic<uint32_t> g_live_count{0};
std::atomic<bool> g_playstation{false};
std::atomic<int> g_setting{-1};

int Forced() {  // test: NHL_BUTTON_ICONS=playstation|xbox
  static const int forced = [] {
    const char *v = std::getenv("NHL_BUTTON_ICONS");
    std::string s(v ? v : "");
    for (auto &c : s) c = char(std::tolower(uint8_t(c)));
    return s == "playstation" || s == "ps" ? kPlayStation : s == "xbox" ? kXbox : kAutomatic;
  }();
  return forced;
}

constexpr std::string_view kArt = "fe\\ion\\external\\ion_sports07\\platform\\proxy\\art\\";
constexpr std::string_view kPads[] = {"fe\\ion\\external\\ion_sports07\\components\\stdcontroller.big",
                                      "fe\\ion\\game\\components\\nhlcontrollers.big"};
constexpr std::string_view kLarge = "fe\\ion\\artassets\\controllerbig\\controller_360.big";

bool StartsWithCi(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i)
    if (std::tolower(uint8_t(s[i])) != std::tolower(uint8_t(prefix[i]))) return false;
  return true;
}
bool SameCi(std::string_view a, std::string_view b) { return a.size() == b.size() && StartsWithCi(a, b); }

uint8_t *Host(uint8_t *base, uint32_t a) { return base + a + REX_PHYS_HOST_OFFSET(a); }

// Page by page, and only the pages that differ: each write to a page the GPU cache has read
// makes it read that page again.
void Write(uint8_t *base, Live &live, bool playstation) {
  const Texels &to = live.picture->texels[playstation];
  uint8_t *at = Host(base, live.address);
  for (size_t i = 0; i < to.size(); i += 4096) {
    const size_t n = std::min<size_t>(4096, to.size() - i);
    if (std::memcmp(at + i, to.data() + i, n) != 0) std::memcpy(at + i, to.data() + i, n);
  }
  live.playstation = playstation;
}

// The connected pads as the drivers know them, in slot order.
std::vector<rex::input::PadUse> Pads() {
  std::vector<rex::input::PadUse> pads;
  rex::input::PadUse use;
  if (nhl::dev_pad::AnyScripted()) {  // dev build: the scripted pads stand for the real ones
    for (uint32_t i = 0; i < 2; ++i)
      if (nhl::dev_pad::GetPadUse(i, &use)) pads.push_back(use);
    return pads;
  }
  auto *kernel = REX_KERNEL_STATE();
  auto *runtime = kernel ? kernel->emulator() : nullptr;
  auto *input = runtime ? static_cast<rex::input::InputSystem *>(runtime->input_system()) : nullptr;
  for (uint32_t i = 0; input && i < 4; ++i)
    if (input->GetPadUse(i, &use) && use.connected) pads.push_back(use);
  return pads;
}

void Show(bool playstation, const std::string &why) {
  const auto start = std::chrono::steady_clock::now();
  size_t count = 0;
  {
    std::lock_guard<std::mutex> guard(g_mutex);
    g_playstation.store(playstation);
    uint8_t *base = REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t *>(0);
    for (auto it = g_live.begin(); it != g_live.end();) {
      auto &[texture, live] = *it;
      // Never over anything but the picture put there last.
      const Texels &now = live.picture->texels[live.playstation];
      if ((REX_LOAD_U32(texture + 32) & ~0xFFFu) != live.address ||
          std::memcmp(Host(base, live.address), now.data(), now.size()) != 0) {
        REXLOG_WARN("[ps-buttons] {} is not at {:08X} any more", live.picture->name, live.address);
        it = g_live.erase(it);
        continue;
      }
      if (live.playstation != playstation) Write(base, live, playstation), ++count;
      ++it;
    }
    g_live_count.store(uint32_t(g_live.size()));
  }
  REXLOG_INFO("[ps-buttons] {} button icons ({}): {} loaded pictures exchanged in {:.2f} ms",
              playstation ? "PlayStation" : "Xbox", why, count,
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
}

std::jthread g_follow;

void Follow(std::stop_token stop) {
  PadChoice choice;
  uint32_t said = 0;
  bool twin = false;
  for (; !stop.stop_requested(); std::this_thread::sleep_for(std::chrono::milliseconds(25))) {
    const auto pads = Pads();
    const bool automatic = choice.Next(pads, nhl::pad_tuning::IgnoreExtraPads(), rex::input::PadUseNow());
    std::string pad = "no controller";
    for (const auto &p : pads)
      if (p.device == choice.device()) pad = fmt::format("controller {:04X}:{:04X}", p.vendor, p.product);
    if (choice.device() != said || choice.twin() != twin) {
      said = choice.device(), twin = choice.twin();
      REXLOG_INFO("[ps-buttons] {} is the one in use{}: {}", pad, twin ? " (there twice)" : "",
                  automatic ? "PlayStation" : "Xbox");
    }
    const int setting = Setting();
    const bool due = setting == kAutomatic ? automatic : setting == kPlayStation;
    if (due != g_playstation.load()) Show(due, setting == kAutomatic ? pad : std::string("setting"));
  }
}

// Both versions of an archive and their textures, made once and kept.
const nhl::branding::ControllerArt &Art(const std::string &key, const std::filesystem::path &host, bool large) {
  static std::unordered_map<std::string, nhl::branding::ControllerArt> made;
  auto [it, fresh] = made.try_emplace(key);
  auto &art = it->second;
  if (!fresh) return art;
  std::ifstream in(host, std::ios::binary);
  const std::vector<uint8_t> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (!raw.empty()) art = large ? nhl::branding::ControllerPicture(raw) : nhl::branding::ControllerButton(raw, key);
  bool same = art.texels[0].size() == art.texels[1].size();
  for (size_t i = 0; same && i < art.texels[0].size(); ++i)
    same = art.texels[0][i].size() == art.texels[1][i].size();
  if (!same) {
    REXLOG_WARN("[ps-buttons] {}: the two versions differ in size, kept", key);
    art = {};
  }
  std::lock_guard<std::mutex> guard(g_mutex);
  for (size_t i = 0; i < art.texels[0].size(); ++i)
    if (art.texels[0][i] != art.texels[1][i])
      g_pictures.push_back(std::make_unique<Picture>(
          Picture{fmt::format("{}/{}", key, i), {std::move(art.texels[0][i]), std::move(art.texels[1][i])}}));
  // Test: NHL_PS_BUTTONS_DUMP=<dir> also writes each PlayStation archive there
  // (tools/e2e/ps_button_icons.ps1 makes a contact sheet of them).
  if (const char *dump = std::getenv("NHL_PS_BUTTONS_DUMP"); art.file[1] && dump && *dump) {
    std::error_code ec;
    std::filesystem::create_directories(dump, ec);
    std::ofstream(std::filesystem::path(dump) / (key + ".big"), std::ios::binary)
        .write(reinterpret_cast<const char *>(art.file[1]->data()), std::streamsize(art.file[1]->size()));
  }
  return art;
}

}  // namespace

bool PlayStationPad() { return g_playstation.load(std::memory_order_relaxed); }

std::string PlayStationWords(std::string_view line) {
  static constexpr std::pair<std::string_view, std::string_view> kNames[] = {
      {"LB/RB", "L1/R1"}, {"LB", "L1"}, {"RB", "R1"}, {"LT", "L2"}, {"RT", "R2"},  {"START", "OPTIONS"},
      {"BACK", "CREATE"}, {"A", "CROSS"}, {"B", "CIRCLE"}, {"X", "SQUARE"}, {"Y", "TRIANGLE"}};
  std::string out;
  for (size_t i = 0; i < line.size();) {
    const auto rest = line.substr(i);
    const auto name = std::find_if(std::begin(kNames), std::end(kNames), [&](const auto &n) {
      return rest.starts_with(n.first) && rest.substr(n.first.size()).starts_with("  ") &&
             (i == 0 || (i > 1 && line[i - 1] == ' ' && line[i - 2] == ' '));
    });
    if (name == std::end(kNames)) {
      out += line[i++];
    } else {
      out += name->second;
      i += name->first.size();
    }
  }
  return out;
}

int Setting() {
  if (const int f = Forced()) return f;
  int s = g_setting.load(std::memory_order_relaxed);
  if (s < 0) g_setting.store(s = nhl::LoadInt("button_icons", kAutomatic, kAutomatic, kPlayStation));
  return s;
}

void SetSetting(int icons) {
  g_setting.store(std::clamp<int>(icons, kAutomatic, kPlayStation));
  nhl::SaveSetting("button_icons", std::to_string(g_setting.load()));
}

void Start() {
  // The first pictures of a forced kind are right from the start; a pad's kind is known once the
  // window has it.
  g_playstation.store(Setting() == kPlayStation);
  static constexpr const char *kNames[] = {"automatic", "Xbox", "PlayStation"};
  REXLOG_INFO("[ps-buttons] button icons: {}", kNames[Setting()]);
  g_follow = std::jthread(Follow);
}

void Stop() { g_follow = {}; }

std::shared_ptr<const std::vector<uint8_t>> Serve(std::string_view path, const std::filesystem::path &host) {
  const bool large = SameCi(path, kLarge);
  if (!large && !StartsWithCi(path, kArt) &&
      std::none_of(std::begin(kPads), std::end(kPads), [&](auto p) { return SameCi(path, p); }))
    return nullptr;
  std::string stem(path.substr(path.rfind('\\') + 1));
  for (auto &c : stem) c = char(std::tolower(uint8_t(c)));
  if (stem.size() < 5 || stem.compare(stem.size() - 4, 4, ".big") != 0) return nullptr;
  stem.resize(stem.size() - 4);
  if (nhl::mods::Provides(path)) return nullptr;
  static std::mutex making;
  std::lock_guard<std::mutex> guard(making);
  return Art(stem, host, large).file[PlayStationPad()];
}

namespace {
const Picture *Find(const uint8_t *xpr, uint32_t size) {  // `size`: of the data in the archive
  for (const auto &p : g_pictures)
    for (const Texels &t : p->texels)
      if (t.size() <= size && std::memcmp(xpr, t.data(), t.size()) == 0) return p.get();
  return nullptr;
}
uint32_t Big(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
}  // namespace
}  // namespace nhl::ps_buttons

using namespace nhl::ps_buttons;

REX_HOOK_RAW(sub_82748A20) {
  const uint8_t *xpr = Host(base, ctx.r3.u32);
  const Picture *picture = nullptr;
  if (Big(xpr) == 0x58505232 && Big(xpr + 4) == 84) {
    std::lock_guard<std::mutex> guard(g_mutex);
    picture = Find(xpr + 96, Big(xpr + 8));
  }
  __imp__sub_82748A20(ctx, base);
  const uint32_t texture = ctx.r3.u32;
  if (!picture || !texture) return;
  const uint32_t address = REX_LOAD_U32(texture + 32) & ~0xFFFu;
  std::lock_guard<std::mutex> guard(g_mutex);
  // Which of the two the archive had when it was read may have changed since.
  Live live{picture, address, false};
  Write(base, live, g_playstation.load());
  g_live[texture] = live;
  g_live_count.store(uint32_t(g_live.size()));
}

REX_HOOK_RAW(sub_8272BAD0) {
  if (g_live_count.load(std::memory_order_relaxed)) {
    std::lock_guard<std::mutex> guard(g_mutex);
    if (g_live.erase(REX_LOAD_U32(ctx.r3.u32 + 52))) g_live_count.store(uint32_t(g_live.size()));
  }
  __imp__sub_8272BAD0(ctx, base);
}
