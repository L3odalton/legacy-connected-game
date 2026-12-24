// shared/diagnostics/hang_watchdog.h for the native Linux build: the same report as
// shared/diagnostics/hang_watchdog.cpp. Each thread writes its own call stack, in a signal
// handler, while the watchdog waits for it.

#include "shared/diagnostics/hang_watchdog.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <pthread.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <unwind.h>

#include <rex/logging.h>

#include "shared/diagnostics/crash_report.h"
#include "shared/renderer/core/nhl_vk_backend.h"

namespace nhl::hang {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int kMaxFrames = 32;
const int kSignal = SIGRTMAX - 3;

// What the asked thread fills in. One at a time.
struct Stack {
  std::atomic<pid_t> wanted{0};
  std::atomic<bool> done{false};
  int frames = 0;
  uintptr_t pc[kMaxFrames] = {};
} g_stack;

_Unwind_Reason_Code OnFrame(_Unwind_Context* frame, void*) {
  if (g_stack.frames >= kMaxFrames) return _URC_END_OF_STACK;
  g_stack.pc[g_stack.frames++] = _Unwind_GetIP(frame);
  return _URC_NO_REASON;
}
void OnSignal(int) {
  const int error = errno;
  pid_t me = pid_t(syscall(SYS_gettid));
  if (g_stack.wanted.compare_exchange_strong(me, 0)) {
    _Unwind_Backtrace(OnFrame, nullptr);
    g_stack.done.store(true, std::memory_order_release);
  }
  errno = error;
}

struct ThreadDump {
  pid_t tid = 0;
  std::string name;
  uint64_t cpu_ms = 0;
  int64_t cpu_last_ms = 0;
  std::vector<uintptr_t> pc;
};

// User and kernel time of a thread, from /proc/self/task/<tid>/schedstat (nanoseconds).
uint64_t CpuMs(pid_t tid) {
  uint64_t ns = 0;
  std::ifstream("/proc/self/task/" + std::to_string(tid) + "/schedstat") >> ns;
  return ns / 1000000;
}

std::vector<ThreadDump> DumpThreads() {
  std::vector<ThreadDump> out;
  const pid_t self = pid_t(syscall(SYS_gettid));
  std::error_code ec;
  for (const auto& task : std::filesystem::directory_iterator("/proc/self/task", ec)) {
    ThreadDump d;
    d.tid = pid_t(std::strtol(task.path().filename().c_str(), nullptr, 10));
    if (d.tid == self) continue;
    std::ifstream comm(task.path() / "comm");
    std::getline(comm, d.name);
    d.cpu_ms = CpuMs(d.tid);
    out.push_back(std::move(d));
  }
  std::this_thread::sleep_for(std::chrono::seconds(1));  // CPU used over a second: spinning or waiting
  for (ThreadDump& d : out) {
    const uint64_t cpu = CpuMs(d.tid);
    d.cpu_last_ms = int64_t(cpu - d.cpu_ms);
    d.cpu_ms = cpu;
    g_stack.frames = 0;
    g_stack.done = false;
    g_stack.wanted = d.tid;
    if (syscall(SYS_tgkill, getpid(), d.tid, kSignal) != 0) continue;
    for (int i = 0; i < 200 && !g_stack.done.load(std::memory_order_acquire); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    pid_t asked = d.tid;
    if (!g_stack.done.load(std::memory_order_acquire)) {
      // It never ran (stopped in the kernel): take the request back, unless it is at it now.
      if (g_stack.wanted.compare_exchange_strong(asked, 0)) continue;
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      if (!g_stack.done.load(std::memory_order_acquire)) break;
    }
    d.pc.assign(g_stack.pc, g_stack.pc + g_stack.frames);
  }
  return out;
}

void Report(double stalled_s, uint64_t swaps, int number) {
  const std::vector<ThreadDump> threads = DumpThreads();
  const time_t now = time(nullptr);
  tm t{};
  gmtime_r(&now, &t);
  std::string text;
  char line[512];
  std::snprintf(line, sizeof line,
                "RinkSide freeze report\nversion: %s\nsystem: Linux\nonline: %s\n"
                "time (UTC): %04d-%02d-%02d %02d:%02d:%02d\n"
                "no new game frame for %.1f s (guest swaps stuck at %llu), report %d this session\nthreads: %zu\n",
                nhl::crash::Version(), nhl::crash::Online() ? "yes" : "no", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                t.tm_hour, t.tm_min, t.tm_sec, stalled_s, (unsigned long long)swaps, number, threads.size());
  text += line;
  REXLOG_WARN("[hang] no new game frame for {:.1f} s (swaps stuck at {}): thread stacks follow", stalled_s, swaps);
  for (const ThreadDump& d : threads) {
    std::snprintf(line, sizeof line, "\nthread %d \"%s\": cpu %lld ms in the last second (%llu ms in all)\n", d.tid,
                  d.name.c_str(), (long long)d.cpu_last_ms, (unsigned long long)d.cpu_ms);
    text += line;
    std::string summary;  // the leaf, then the first game functions
    int guest = 0;
    for (size_t i = 0; i < d.pc.size(); ++i) {
      char where[256];
      nhl::crash::FormatWhere(d.pc[i], where, sizeof where);
      std::snprintf(line, sizeof line, "  #%02zu %s\n", i, where);
      text += line;
      if (i == 2) {  // below the signal handler and the kernel's trampoline
        summary = where;
      } else if (i > 2 && guest < 5 && std::strstr(where, "sub_")) {
        summary += " < " + std::string(where);
        ++guest;
      }
    }
    REXLOG_WARN("[hang] t{} \"{}\" cpu {} ms/s: {}", d.tid, d.name, d.cpu_last_ms, summary);
  }
  const std::filesystem::path dir = nhl::crash::ReportDir();
  if (dir.empty()) return;  // crash reports are off (NHL_CRASH_REPORT=0)
  std::snprintf(line, sizeof line, "crash_%04d%02d%02d-%02d%02d%02d_hang.txt", t.tm_year + 1900, t.tm_mon + 1,
                t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
  std::ofstream file(dir / line, std::ios::binary);
  if (file.write(text.data(), std::streamsize(text.size()))) REXLOG_WARN("[hang] wrote {}", line);
}

void Run() {
  int limit_s = 10;
  if (const char* v = std::getenv("NHL_HANG_SECONDS"); v && std::atoi(v) >= 3) limit_s = std::atoi(v);
  uint64_t last = nhl::graphics::VkSwapCount();
  auto changed = Clock::now();
  bool armed = false, reported = false;
  int reports = 0;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const uint64_t swaps = nhl::graphics::VkSwapCount();
    const auto now = Clock::now();
    if (swaps != last) {
      if (reported)
        REXLOG_WARN("[hang] game frames again after {:.1f} s", std::chrono::duration<double>(now - changed).count());
      last = swaps;
      changed = now;
      armed = true;  // frames have been coming: a stop from here on is a freeze
      reported = false;
      continue;
    }
    if (!armed || reported || reports >= 3) continue;
    const double stalled = std::chrono::duration<double>(now - changed).count();
    if (stalled < limit_s) continue;
    reported = true;
    Report(stalled, swaps, ++reports);
  }
}

}  // namespace

void Start() {
  static bool started = false;
  if (started) return;
  started = true;
  if (const char* v = std::getenv("NHL_HANG_WATCHDOG"); v && *v == '0') return;
  struct sigaction action {};
  action.sa_handler = OnSignal;
  action.sa_flags = SA_RESTART | SA_ONSTACK;
  sigaction(kSignal, &action, nullptr);
  std::thread([] {
    pthread_setname_np(pthread_self(), "Hang watchdog");
    Run();
  }).detach();
}

void TestStall() {
  static const int after_s = [] {
    const char* v = std::getenv("NHL_HANG_TEST");
    return v ? std::atoi(v) : 0;
  }();
  if (after_s <= 0) return;
  static const auto first = Clock::now();
  static std::atomic<bool> done{false};
  if (Clock::now() - first < std::chrono::seconds(after_s) || done.exchange(true)) return;
  REXLOG_WARN("[test] hang test: the render thread sleeps 20 s");
  std::this_thread::sleep_for(std::chrono::seconds(20));
}

}  // namespace nhl::hang
