// Scripted controller for unattended test runs: NHL_DEV_PAD=<command file>.
//
// A host thread polls the command file every 50 ms; whatever it holds is run in
// order and the file is taken away (renamed to <file>.taken, read, deleted), so
// a driver script can append commands while the game runs. Pad 0 then reads the scripted state alone: a controller or
// keyboard on the PC would reach every test copy at once, focused or not
// (NHL_DEV_PAD_REAL=1 merges the real controller back in; with NHL_INPUT_FOCUS=1
// only into the copy whose window is in front). One command per line:
//   A | B | X | Y | START | BACK | GUIDE | UP | DOWN | LEFT | RIGHT | LB | RB | LS | RS [ms]
//                       tap a button (held 120 ms by default); LB+BACK: both at once
//   LT | RT [ms]        pull a trigger fully
//   LX | LY | RX | RY <v> [ms]
//                       hold a stick axis at v (-32768..32767), 500 ms default
//   wait <ms>           do nothing for ms
//   tick <n> [button [ticks]]
//                       wait until the match's A tick n has started (NHL_DEV_BENCHSEED on);
//                       with a button, hold it from A tick n for ticks A ticks (default 4),
//                       timed by the sim rather than by this thread, so the game sees the
//                       press on the same game state in every run
//   shot <name>         write the game's presented image to <name>.png beside
//                       the command file
//   trace <name> [frames]
//                       record the GPU commands of the next frames (default 1), with all the
//                       memory they read, to <name>.xtr beside the command file, and wait until it
//                       is complete. NHL_REPLAY_XTR draws it again. Vulkan only, and only at
//                       NHL_VK_SS=1: the EDRAM contents cannot be saved at a higher scale.
//   mark <text>         log "[dev-pad] mark <text>" (for timing a run)
//   say <text>          post a text-chat line as if typed (online/client/social/chat.h)
//   volume <key> <0..10>
//                       set a volume as the F1 menu does: live, and in the settings file
//                       (keys: shared/media/volumes.cpp)
//   accept | decline    answer the waiting game invite (the overlay's buttons)
//   real on | off       merge the real controller in from now on (or stop), as
//                       NHL_DEV_PAD_REAL=1 does from the start: a rig hands a person the
//                       copy in front (NHL_INPUT_FOCUS=1) for what a script cannot play,
//                       such as a shootout that would otherwise never end
//   kind xbox | playstation | other | none
//                       from now on this pad is a newly plugged in one of that kind, or is unplugged
//                       (for the button icons only: shared/input/ps_buttons.cpp). Xbox at the start
// NHL_DEV_PAD2=<command file> is the same for pad 1 (a second controller on this PC; never merged
// with a real one).
// Unset = pass-through.

#include "shared/diagnostics/dev_pad.h"
#include "online/client/social/chat.h"
#include "shared/diagnostics/menu_probe.h"
#include "shared/media/volumes.h"
#include "shared/renderer/core/sync_shaders.h"
#include "online/client/network/online.h"
#include "online/client/diagnostics/probe.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/graphics/graphics_system.h>
#include <rex/graphics/trace_protocol.h>
#include <rex/graphics/xenos.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/ui/presenter.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "tools/replay/src/image_dump.h"

namespace nhl::dev_pad {
namespace {

constexpr uint32_t kXErrorSuccess = 0x0;

struct Scripted {
  std::atomic<uint16_t> buttons{0};
  std::atomic<uint8_t> lt{0}, rt{0};
  std::atomic<int16_t> lx{0}, ly{0}, rx{0}, ry{0};
  std::atomic<uint32_t> packet{0};
  // tick <n> <button>: held while the A tick count is in [tick_from, tick_to).
  std::atomic<uint16_t> tick_button{0};
  std::atomic<uint32_t> tick_from{0}, tick_to{0};
};
Scripted g_pads[2];
// What the drivers keep for a real pad (rex/input/pad_use.h).
std::mutex g_use_mutex;
rex::input::PadUseTracker g_uses[2];
thread_local uint32_t t_user = 0;  // the pad this worker thread plays
// "real on|off": -1 = NHL_DEV_PAD_REAL decides, else 0 / 1.
std::atomic<int> g_real{-1};

const std::string& CommandFile(uint32_t user) {
  static const auto path = [](const char* name) {
    const char* v = std::getenv(name);
    return std::string(v ? v : "");
  };
  static const std::string paths[2] = {path("NHL_DEV_PAD"), path("NHL_DEV_PAD2")};
  return paths[user];
}

void Bump() { g_pads[t_user].packet.fetch_add(1, std::memory_order_relaxed); }

void Hold(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void Shot(const std::string& name) {
  auto* gs = static_cast<rex::graphics::GraphicsSystem*>(
      REX_KERNEL_STATE()->emulator()->graphics_system());
  auto* presenter = gs ? gs->presenter() : nullptr;
  rex::ui::RawImage img;
  if (!presenter || !presenter->CaptureGuestOutput(img) || !img.width || !img.height) {
    REXLOG_WARN("[dev-pad] shot {}: no guest output", name);
    return;
  }
  std::vector<uint8_t> rgba(size_t(img.width) * img.height * 4);
  for (uint32_t y = 0; y < img.height; ++y) {
    for (uint32_t x = 0; x < img.width; ++x) {
      const uint8_t* src = img.data.data() + size_t(y) * img.stride + x * 4;
      uint8_t* dst = rgba.data() + (size_t(y) * img.width + x) * 4;
      dst[0] = src[0];
      dst[1] = src[1];
      dst[2] = src[2];
      dst[3] = 255;
    }
  }
  auto path = std::filesystem::path(CommandFile(t_user)).parent_path() / (name + ".png");
  nhl::replay::WritePng(path.string(), img.width, img.height, rgba.data());
  REXLOG_INFO("[dev-pad] shot {}", path.string());
}

// One trace at a time, between the pads' threads and the command processor.
std::mutex g_trace_run;  // held by a pad thread for a whole "trace" command
std::mutex g_trace_mutex;
std::condition_variable g_trace_cv;
TraceRequest g_trace_request;
// kCancelled: the pad gave up on a recording that had begun. The command processor
// ends it at its next swap and then cleans up in the pad's place (TraceClosed).
enum class TracePhase { kIdle, kRequested, kRecording, kClosed, kCancelled };
TracePhase g_trace_phase = TracePhase::kIdle;

// What a trace holds, read back from the finished file: a trace that lacks
// something still replays, only to a wrong picture, so the log has to tell.
struct TraceSummary {
  bool complete = false;  // the file ends where a command ends
  uint32_t draws = 0, swaps = 0, memory_ranges = 0, edram_snapshots = 0;
  // Draws ahead of the first vertex shader load use a shader that was set before
  // the trace and is not in it.
  uint32_t draws_without_shader = 0;
  uint64_t memory_bytes = 0, file_bytes = 0;
};

TraceSummary ReadTraceSummary(const std::filesystem::path& path) {
  namespace gfx = rex::graphics;
  TraceSummary s;
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  if (!f) return s;
  std::vector<char> data(size_t(f.tellg()));
  f.seekg(0);
  if (!f.read(data.data(), std::streamsize(data.size()))) return s;
  s.file_bytes = data.size();
  size_t pos = sizeof(gfx::TraceHeader);
  bool ok = pos <= data.size();
  bool have_vertex_shader = false;
  auto read = [&](auto& cmd) {
    if (data.size() - pos < sizeof(cmd)) return ok = false;
    std::memcpy(&cmd, data.data() + pos, sizeof(cmd));
    pos += sizeof(cmd);
    return true;
  };
  auto skip = [&](uint64_t n) {
    if (data.size() - pos < n) return ok = false;
    pos += size_t(n);
    return true;
  };
  while (ok && data.size() - pos >= sizeof(gfx::TraceCommandType)) {
    gfx::TraceCommandType type;
    std::memcpy(&type, data.data() + pos, sizeof(type));
    switch (type) {
      case gfx::TraceCommandType::kPrimaryBufferStart:
      case gfx::TraceCommandType::kIndirectBufferStart:
        skip(sizeof(gfx::PrimaryBufferStartCommand));
        break;
      case gfx::TraceCommandType::kPrimaryBufferEnd:
      case gfx::TraceCommandType::kIndirectBufferEnd:
      case gfx::TraceCommandType::kPacketEnd:
        skip(sizeof(gfx::PacketEndCommand));
        break;
      case gfx::TraceCommandType::kPacketStart: {
        gfx::PacketStartCommand cmd;
        if (!read(cmd)) break;
        const auto* p = reinterpret_cast<const uint8_t*>(data.data()) + pos;
        if (!skip(uint64_t(cmd.count) * 4)) break;
        auto dword = [&](uint32_t i) {
          return uint32_t(p[i * 4]) << 24 | uint32_t(p[i * 4 + 1]) << 16 |
                 uint32_t(p[i * 4 + 2]) << 8 | uint32_t(p[i * 4 + 3]);
        };
        if (cmd.count < 2 || dword(0) >> 30 != 3) break;
        const uint32_t opcode = (dword(0) >> 8) & 0x7F;
        if (opcode == gfx::xenos::PM4_DRAW_INDX || opcode == gfx::xenos::PM4_DRAW_INDX_2) {
          ++s.draws;
          if (!have_vertex_shader) ++s.draws_without_shader;
        } else if (opcode == gfx::xenos::PM4_IM_LOAD ||
                   opcode == gfx::xenos::PM4_IM_LOAD_IMMEDIATE) {
          // The shader type is in the low bits of the first dword: 0 = vertex.
          if (!(dword(1) & 3)) have_vertex_shader = true;
        }
        break;
      }
      case gfx::TraceCommandType::kMemoryRead:
      case gfx::TraceCommandType::kMemoryWrite: {
        gfx::MemoryCommand cmd;
        if (!read(cmd) || !skip(cmd.encoded_length)) break;
        ++s.memory_ranges;
        s.memory_bytes += cmd.decoded_length;
        break;
      }
      case gfx::TraceCommandType::kEdramSnapshot: {
        gfx::EdramSnapshotCommand cmd;
        if (read(cmd) && skip(cmd.encoded_length)) ++s.edram_snapshots;
        break;
      }
      case gfx::TraceCommandType::kEvent: {
        gfx::EventCommand cmd;
        if (read(cmd)) ++s.swaps;  // the only event there is
        break;
      }
      case gfx::TraceCommandType::kRegisters: {
        gfx::RegistersCommand cmd;
        if (read(cmd)) skip(cmd.encoded_length);
        break;
      }
      case gfx::TraceCommandType::kGammaRamp: {
        gfx::GammaRampCommand cmd;
        if (read(cmd)) skip(cmd.encoded_length);
        break;
      }
      default:
        ok = false;
        break;
    }
  }
  s.complete = ok && pos == data.size();
  return s;
}

void Trace(const std::string& name, uint32_t frames) {
  namespace fs = std::filesystem;
  std::lock_guard<std::mutex> run(g_trace_run);
  const fs::path path = fs::path(CommandFile(t_user)).parent_path() / (name + ".xtr");
  // The SDK picks the file's name, so it writes into a folder of its own. The
  // trace gets its real name only once it is complete.
  const fs::path folder = path.string() + ".part";
  {
    // A cancelled recording still has its file open, perhaps in the same folder.
    std::unique_lock<std::mutex> lock(g_trace_mutex);
    if (!g_trace_cv.wait_for(lock, std::chrono::seconds(60),
                             [] { return g_trace_phase == TracePhase::kIdle; })) {
      REXLOG_WARN("[dev-pad] trace {}: the cancelled trace before it is still open", name);
      return;
    }
  }
  std::error_code ec;
  fs::remove(path, ec);
  // Left behind by a run that ended while it was recording.
  fs::remove_all(folder, ec);
  if (!fs::create_directories(folder, ec)) {
    REXLOG_WARN("[dev-pad] trace {}: cannot create {}: {}", name, folder.string(),
                ec ? ec.message() : "the old one could not be removed");
    return;
  }
  // A draw whose pipeline is still compiling is dropped before its vertex buffers
  // are requested, so they would be missing from the trace: compile in line.
  nhl::sync_shaders::Force();
  const auto start = std::chrono::steady_clock::now();
  bool closed;
  bool cancelled = false;
  {
    std::unique_lock<std::mutex> lock(g_trace_mutex);
    g_trace_request = {folder, std::max(1u, frames)};
    g_trace_phase = TracePhase::kRequested;
    closed = g_trace_cv.wait_for(lock, std::chrono::seconds(60),
                                 [] { return g_trace_phase == TracePhase::kClosed; });
    // Until the file is closed the draws still go into it, so the shaders stay in
    // line and the folder stays: TraceClosed ends both.
    cancelled = !closed && g_trace_phase == TracePhase::kRecording;
    g_trace_phase = cancelled ? TracePhase::kCancelled : TracePhase::kIdle;
  }
  if (!cancelled) nhl::sync_shaders::Release();
  if (!closed) {
    REXLOG_WARN("[dev-pad] trace {}: not finished after 60 s (Vulkan backend? frames swapping?){}",
                name, cancelled ? ", cancelled" : "");
    if (!cancelled) fs::remove_all(folder, ec);
    return;
  }
  fs::path recorded;
  for (const auto& e : fs::directory_iterator(folder, ec)) recorded = e.path();
  if (recorded.empty()) {
    REXLOG_WARN("[dev-pad] trace {}: no file was written", name);
    fs::remove_all(folder, ec);
    return;
  }
  const TraceSummary s = ReadTraceSummary(recorded);
  fs::rename(recorded, path, ec);
  if (ec) {
    REXLOG_WARN("[dev-pad] trace {}: cannot rename {}: {}", name, recorded.string(), ec.message());
    return;
  }
  fs::remove_all(folder, ec);
  REXLOG_INFO(
      "[dev-pad] trace {}: frames={} draws={} memory={:.1f} MB in {} ranges edram={} "
      "file={:.1f} MB ms={}",
      path.string(), s.swaps, s.draws, double(s.memory_bytes) / 1048576.0, s.memory_ranges,
      s.edram_snapshots, double(s.file_bytes) / 1048576.0,
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                            start)
          .count());
  if (!s.complete || s.swaps != std::max(1u, frames) || !s.draws || !s.memory_ranges ||
      !s.edram_snapshots || s.draws_without_shader) {
    REXLOG_WARN(
        "[dev-pad] trace {} is incomplete: complete={} frames={} edram={} draws before the first "
        "vertex shader={}",
        name, s.complete, s.swaps, s.edram_snapshots, s.draws_without_shader);
  }
}

uint16_t ButtonBit(const std::string& c) {
  if (const size_t plus = c.find('+'); plus != std::string::npos)  // LB+BACK: both at once
    return uint16_t(ButtonBit(c.substr(0, plus)) | ButtonBit(c.substr(plus + 1)));
  using namespace rex::input;
  if (c == "A") return X_INPUT_GAMEPAD_A;
  if (c == "B") return X_INPUT_GAMEPAD_B;
  if (c == "X") return X_INPUT_GAMEPAD_X;
  if (c == "Y") return X_INPUT_GAMEPAD_Y;
  if (c == "START") return X_INPUT_GAMEPAD_START;
  if (c == "BACK") return X_INPUT_GAMEPAD_BACK;
  if (c == "GUIDE") return 0x0400;  // the Xbox button: opens the F1 menu
  if (c == "UP") return X_INPUT_GAMEPAD_DPAD_UP;
  if (c == "DOWN") return X_INPUT_GAMEPAD_DPAD_DOWN;
  if (c == "LEFT") return X_INPUT_GAMEPAD_DPAD_LEFT;
  if (c == "RIGHT") return X_INPUT_GAMEPAD_DPAD_RIGHT;
  if (c == "LB") return X_INPUT_GAMEPAD_LEFT_SHOULDER;
  if (c == "RB") return X_INPUT_GAMEPAD_RIGHT_SHOULDER;
  if (c == "LS") return X_INPUT_GAMEPAD_LEFT_THUMB;
  if (c == "RS") return X_INPUT_GAMEPAD_RIGHT_THUMB;
  return 0;
}

void Run(const std::string& line) {
  std::istringstream in(line);
  std::string cmd;
  if (!(in >> cmd)) return;
  if (cmd == "wait") {
    uint32_t ms = 0;
    in >> ms;
    Hold(ms);
  } else if (cmd == "tick") {
    uint32_t n = 0, len = 4;
    std::string button;
    in >> n >> button >> len;
    const uint16_t bit = ButtonBit(button);
    if (bit) {
      g_pads[t_user].tick_from = n;
      g_pads[t_user].tick_to = n + len;
      g_pads[t_user].tick_button = bit;
      n += len;
    }
    while (nhl::dev::BenchATicks() < n) Hold(1);
    if (bit) {
      g_pads[t_user].tick_button = 0;
      g_pads[t_user].packet.fetch_add(2, std::memory_order_relaxed);  // differs from both held and before
    }
  } else if (cmd == "shot") {
    std::string name;
    in >> name;
    Shot(name.empty() ? "shot" : name);
  } else if (cmd == "trace") {
    std::string name;
    uint32_t frames = 1;
    in >> name >> frames;
    // A failed read leaves 0 behind.
    Trace(name.empty() ? "trace" : name, std::max(1u, frames));
  } else if (cmd == "mark") {
    std::string rest;
    std::getline(in, rest);
    REXLOG_INFO("[dev-pad] mark{}", rest);
    nhl::menu_probe::Log("mark{}", rest);
  } else if (cmd == "say") {
    std::string rest;
    std::getline(in, rest);
    nhl::chat::Post(rest);
  } else if (cmd == "volume") {
    std::string key;
    int level = 0;
    in >> key >> level;
    REXLOG_INFO("[dev-pad] volume {} {}{}", key, level, nhl::volumes::SetByKey(key, level) ? "" : ": unknown key");
  } else if (cmd == "real") {
    std::string state;
    in >> state;
    g_real = state == "off" ? 0 : 1;
    REXLOG_INFO("[dev-pad] real controller {}", g_real.load() ? "on" : "off");
  } else if (cmd == "format") {
    int skaters = 0;
    in >> skaters;
    REXLOG_INFO("[dev-pad] format {} queued={}", skaters, nhl::online::RequestFormat(skaters));
  } else if (cmd == "accept" || cmd == "decline") {
    REXLOG_INFO("[dev-pad] {} the game invite", cmd);
    nhl::online::AnswerInvite(cmd == "accept");
  } else if (cmd == "invite") {
    // invite <friendly|game|league> <name> [seconds] [league name]: as if one had arrived.
    std::string kind, name, league;
    int seconds = 0;
    in >> kind >> name >> seconds;
    std::getline(in >> std::ws, league);
    using nhl::online::InviteKind;
    nhl::online::TestInvite(kind == "league" ? InviteKind::League : kind == "game" ? InviteKind::LeagueGame
                                                                                   : InviteKind::Friendly,
                            name, seconds, league);
  } else if (cmd == "VIEWMENU") {  // Menu pressed while View is held: the F1 menu
    g_pads[t_user].buttons |= 0x0020;
    Bump();
    Hold(200);
    g_pads[t_user].buttons |= 0x0010;
    Bump();
    Hold(200);
    g_pads[t_user].buttons &= uint16_t(~0x0030);
    Bump();
  } else if (cmd == "kind") {
    using rex::input::PadKind;
    std::string kind;
    in >> kind;
    std::lock_guard<std::mutex> lock(g_use_mutex);
    if (kind == "none") g_uses[t_user] = {};
    else g_uses[t_user].Connect(kind == "playstation" ? PadKind::kPlayStation : kind == "xbox" ? PadKind::kXbox : PadKind::kUnknown, 0, 0);
    REXLOG_INFO("[dev-pad] pad {} is now: {}", t_user, kind);
  } else if (cmd == "picker") {
    nhl::online::OpenInvites();
  } else if (cmd == "LT" || cmd == "RT") {
    uint32_t ms = 120;
    in >> ms;
    auto& t = cmd == "LT" ? g_pads[t_user].lt : g_pads[t_user].rt;
    t = 255;
    Bump();
    Hold(ms);
    t = 0;
    Bump();
  } else if (cmd == "LX" || cmd == "LY" || cmd == "RX" || cmd == "RY") {
    int v = 0;
    uint32_t ms = 500;
    in >> v >> ms;
    auto& a = cmd == "LX" ? g_pads[t_user].lx : cmd == "LY" ? g_pads[t_user].ly : cmd == "RX" ? g_pads[t_user].rx : g_pads[t_user].ry;
    a = int16_t(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
    Bump();
    Hold(ms);
    a = 0;
    Bump();
  } else if (uint16_t bit = ButtonBit(cmd)) {
    uint32_t ms = 120;
    in >> ms;
    nhl::probe::OnPress(bit);
    nhl::menu_probe::Log("press {:04x}", bit);
    g_pads[t_user].buttons |= bit;
    Bump();
    Hold(ms);
    nhl::menu_probe::Log("release {:04x}", bit);
    g_pads[t_user].buttons &= uint16_t(~bit);
    Bump();
  } else {
    REXLOG_WARN("[dev-pad] unknown command: {}", line);
  }
}

void Worker(uint32_t user) {
  t_user = user;
  const std::string path = CommandFile(user);
  const std::string taken = path + ".taken";
  REXLOG_INFO("[dev-pad] reading commands from {}", path);
  for (;;) {
    // Take the file away by renaming it, so a driver's append lands in a fresh
    // file rather than between a read and a truncate. A leftover .taken (its
    // writer still had it open) is finished first.
    if (GetFileAttributesA(taken.c_str()) != INVALID_FILE_ATTRIBUTES ||
        MoveFileExA(path.c_str(), taken.c_str(), 0)) {
      // No sharing: fails while a writer still holds the old file, so a line
      // is never read half written. Deleted on close.
      HANDLE h = CreateFileA(taken.c_str(), GENERIC_READ | DELETE, 0, nullptr, OPEN_EXISTING,
                             FILE_FLAG_DELETE_ON_CLOSE, nullptr);
      if (h != INVALID_HANDLE_VALUE) {
        std::string text;
        char buf[4096];
        DWORD got = 0;
        while (ReadFile(h, buf, sizeof(buf), &got, nullptr) && got) text.append(buf, got);
        CloseHandle(h);
        std::istringstream in(text);
        for (std::string l; std::getline(in, l);) {
          if (!l.empty() && l.back() == '\r') l.pop_back();
          if (!l.empty()) Run(l);
        }
      }
    }
    Hold(50);
  }
}

bool Enabled(uint32_t user) {
  static const auto start = [](uint32_t u) {
    if (CommandFile(u).empty()) return false;
    {
      std::lock_guard<std::mutex> lock(g_use_mutex);
      g_uses[u].Connect(rex::input::PadKind::kXbox, 0, 0);
    }
    std::thread(Worker, u).detach();
    return true;
  };
  static const bool on[2] = {start(0), start(1)};
  return user < 2 && on[user];
}

}  // namespace

// The real controller plays along on pad 0 (NHL_DEV_PAD_REAL=1, "real on").
static bool MergesReal() {
  static const bool from_env = [] {
    const char* v = std::getenv("NHL_DEV_PAD_REAL");
    return v && *v && *v != '0';
  }();
  const int set = g_real.load(std::memory_order_relaxed);
  return set < 0 ? from_env : set != 0;
}

bool AnyScripted() { return (Enabled(0) || Enabled(1)) && !MergesReal(); }

bool GetPadUse(uint32_t user_index, rex::input::PadUse* out) {
  if (!Enabled(user_index)) return false;
  std::lock_guard<std::mutex> lock(g_use_mutex);
  *out = g_uses[user_index].use;
  return out->connected;
}

bool Connected(uint32_t user_index) { return user_index == 1 && Enabled(1); }

bool TakeTraceRequest(TraceRequest& out) {
  std::lock_guard<std::mutex> lock(g_trace_mutex);
  if (g_trace_phase != TracePhase::kRequested) return false;
  out = g_trace_request;
  g_trace_phase = TracePhase::kRecording;
  return true;
}

bool TraceCancelled() {
  std::lock_guard<std::mutex> lock(g_trace_mutex);
  return g_trace_phase == TracePhase::kCancelled;
}

void TraceClosed() {
  {
    std::lock_guard<std::mutex> lock(g_trace_mutex);
    if (g_trace_phase == TracePhase::kCancelled) {
      // Nobody waits for this one any more: finish what Trace() left open.
      std::error_code ec;
      std::filesystem::remove_all(g_trace_request.folder, ec);
      nhl::sync_shaders::Release();
      g_trace_phase = TracePhase::kIdle;
    } else if (g_trace_phase == TracePhase::kRecording) {
      g_trace_phase = TracePhase::kClosed;
    } else {
      return;
    }
  }
  g_trace_cv.notify_all();
}

static std::atomic<uint16_t> g_tap{0};
static std::atomic<int64_t> g_tap_until{0};
static int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Tap(uint16_t button, uint32_t ms) {
  g_tap.store(button);
  g_tap_until.store(NowMs() + ms);
}

bool GetState(uint32_t user_index, rex::input::X_INPUT_STATE* out, uint32_t* result) {
  if (!Enabled(user_index)) return false;
  const Scripted& pad = g_pads[user_index];
  auto* is = static_cast<rex::input::InputSystem*>(
      REX_KERNEL_STATE()->emulator()->input_system());
  // With two test copies (NHL_INPUT_FOCUS=1) the real controller reaches only the
  // copy in front, as without the dev pad (shared/input/input_block.cpp).
  static const bool needs_focus = [] {
    const char* v = std::getenv("NHL_INPUT_FOCUS");
    return v && *v == '1';
  }();
  bool focused = true;
#ifdef _WIN32
  if (needs_focus) {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    focused = pid == GetCurrentProcessId();
  }
#endif
  rex::input::X_INPUT_STATE real{};
  if (user_index != 0 || !MergesReal() || !focused || is->GetState(0, &real) != kXErrorSuccess)
    std::memset(&real, 0, sizeof(real));
  std::memset(out, 0, sizeof(*out));
  uint16_t tick_button = pad.tick_button.load();
  if (tick_button) {
    const uint32_t t = nhl::dev::BenchATicks();
    if (t < pad.tick_from.load() || t >= pad.tick_to.load()) tick_button = 0;
  }
  if (user_index == 0 && NowMs() < g_tap_until.load()) tick_button |= g_tap.load();
  out->packet_number = real.packet_number + pad.packet.load(std::memory_order_relaxed) + (tick_button ? 1 : 0);
  out->gamepad.buttons = uint16_t(real.gamepad.buttons | pad.buttons.load() | tick_button);
  if (user_index == 0) {
    nhl::probe::OnPadSampled(out->gamepad.buttons);
    nhl::menu_probe::PadSampled(out->gamepad.buttons);
  }
  out->gamepad.left_trigger = std::max(real.gamepad.left_trigger, pad.lt.load());
  out->gamepad.right_trigger = std::max(real.gamepad.right_trigger, pad.rt.load());
  auto axis = [](int16_t r, int16_t s) { return s ? s : r; };
  out->gamepad.thumb_lx = axis(real.gamepad.thumb_lx, pad.lx.load());
  out->gamepad.thumb_ly = axis(real.gamepad.thumb_ly, pad.ly.load());
  out->gamepad.thumb_rx = axis(real.gamepad.thumb_rx, pad.rx.load());
  out->gamepad.thumb_ry = axis(real.gamepad.thumb_ry, pad.ry.load());
  {
    std::lock_guard<std::mutex> lock(g_use_mutex);
    if (g_uses[user_index].use.connected) g_uses[user_index].Update(out->gamepad);
  }
  *result = kXErrorSuccess;
  return true;
}

}  // namespace nhl::dev_pad
