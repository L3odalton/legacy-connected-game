// shared/diagnostics/crash_report.h for the native Linux build: the same report as
// shared/diagnostics/crash_report.cpp writes on Windows, from the runtime's fault handlers and
// from the signals it doesn't take.
//
// It runs in a crashed process, in a signal handler: a static buffer, snprintf and write, no
// heap and no logging library. The cause is on disk before the stack is walked. Only once the
// report is closed is the log flushed, on another thread and for at most half a second.

#include "shared/diagnostics/crash_report.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>

#include <rex/exception_handler.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/thread_state.h>

extern "C" void* _Unwind_FindEnclosingFunction(void* pc);

namespace nhl::crash {
namespace {

struct Func {
  uintptr_t host;
  uint32_t guest;
};

uint8_t* g_guest_base = nullptr;
std::vector<Func> g_funcs;  // sorted by host address; built at Install, read-only after
std::string g_dir;
std::wstring g_dir_wide;
char g_version[64] = "?";
bool g_online = false;
uintptr_t g_exe = 0;
std::atomic<bool> g_busy{false};  // one report per process

char g_buf[48 * 1024];
size_t g_len = 0;
int g_file = -1;

__attribute__((format(printf, 1, 2))) void Add(const char* fmt, ...) {
  if (g_len >= sizeof(g_buf) - 1) return;
  va_list args;
  va_start(args, fmt);
  const int n = std::vsnprintf(g_buf + g_len, sizeof(g_buf) - g_len, fmt, args);
  va_end(args);
  if (n > 0) g_len = std::min(sizeof(g_buf) - 1, g_len + size_t(n));
}

void Flush() {
  for (size_t at = 0; g_file >= 0 && at < g_len;) {
    const ssize_t n = write(g_file, g_buf + at, g_len - at);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    at += size_t(n);
  }
  if (g_file >= 0) fsync(g_file);
  g_len = 0;
}

const Func* GuestFuncAt(uintptr_t pc) {
  if (g_funcs.empty() || pc < g_funcs.front().host) return nullptr;
  auto it = std::upper_bound(g_funcs.begin(), g_funcs.end(), pc,
                             [](uintptr_t v, const Func& f) { return v < f.host; });
  return &*(it - 1);
}

void FormatWhereImpl(uintptr_t pc, char* out, size_t size) {
  Dl_info info{};
  if (!dladdr(reinterpret_cast<void*>(pc), &info) || !info.dli_fbase) {
    std::snprintf(out, size, "%016llX (no module)", (unsigned long long)pc);
    return;
  }
  const uintptr_t module = uintptr_t(info.dli_fbase);
  if (module == g_exe) {
    // A guest function when the function holding pc starts exactly at one's generated entry;
    // otherwise runtime or hook code, and the nearest guest function is only a guess ("?").
    const Func* f = GuestFuncAt(pc);
    if (f && uintptr_t(_Unwind_FindEnclosingFunction(reinterpret_cast<void*>(pc))) == f->host)
      std::snprintf(out, size, "exe+0x%llX sub_%08X+0x%llX", (unsigned long long)(pc - g_exe), f->guest,
                    (unsigned long long)(pc - f->host));
    else if (f)
      std::snprintf(out, size, "exe+0x%llX (near sub_%08X+0x%llX?)", (unsigned long long)(pc - g_exe), f->guest,
                    (unsigned long long)(pc - f->host));
    else
      std::snprintf(out, size, "exe+0x%llX", (unsigned long long)(pc - g_exe));
    return;
  }
  const char* name = info.dli_fname ? info.dli_fname : "?";
  if (const char* slash = std::strrchr(name, '/')) name = slash + 1;
  if (info.dli_sname)
    std::snprintf(out, size, "%s+0x%llX %.80s", name, (unsigned long long)(pc - module), info.dli_sname);
  else
    std::snprintf(out, size, "%s+0x%llX", name, (unsigned long long)(pc - module));
}

void AddWhere(uintptr_t pc) {
  char where[256];
  FormatWhereImpl(pc, where, sizeof where);
  Add("%s", where);
}

struct Registers {
  uint64_t rip, rax, rbx, rcx, rdx, rsi, rdi, rbp, rsp, r8, r9, r10, r11, r12, r13, r14, r15;
};
Registers FromSignal(const void* context) {
  const auto& g = static_cast<const ucontext_t*>(context)->uc_mcontext.gregs;
  auto r = [&](int i) { return uint64_t(g[i]); };
  return {r(REG_RIP), r(REG_RAX), r(REG_RBX), r(REG_RCX), r(REG_RDX), r(REG_RSI), r(REG_RDI), r(REG_RBP), r(REG_RSP),
          r(REG_R8),  r(REG_R9),  r(REG_R10), r(REG_R11), r(REG_R12), r(REG_R13), r(REG_R14), r(REG_R15)};
}

void AddRegisters(const Registers& c) {
  auto x = [](uint64_t v) { return (unsigned long long)v; };
  Add("registers:\n  rax %016llX rbx %016llX rcx %016llX rdx %016llX\n  rsi %016llX rdi %016llX rbp %016llX rsp %016llX\n"
      "  r8  %016llX r9  %016llX r10 %016llX r11 %016llX\n  r12 %016llX r13 %016llX r14 %016llX r15 %016llX\n"
      "  guest base %016llX\n",
      x(c.rax), x(c.rbx), x(c.rcx), x(c.rdx), x(c.rsi), x(c.rdi), x(c.rbp), x(c.rsp), x(c.r8), x(c.r9), x(c.r10),
      x(c.r11), x(c.r12), x(c.r13), x(c.r14), x(c.r15), x(uintptr_t(g_guest_base)));
}

struct Walk {
  uint64_t from;  // frames above this address are the signal handler's own
  int n = 0;
};
_Unwind_Reason_Code OnFrame(_Unwind_Context* frame, void* arg) {
  auto* walk = static_cast<Walk*>(arg);
  int before = 0;
  const uintptr_t pc = _Unwind_GetIPInfo(frame, &before);
  if (walk->from) {
    if (pc != walk->from) return _URC_NO_REASON;
    walk->from = 0;
  }
  Add("  #%02d ", walk->n);
  AddWhere(pc);
  Add("\n");
  return ++walk->n < 64 ? _URC_NO_REASON : _URC_END_OF_STACK;
}
void AddStack(uint64_t from) {
  Add("stack:\n");
  Walk walk{from};
  _Unwind_Backtrace(OnFrame, &walk);
  if (!walk.n) {  // the walk never came past the signal frame
    walk.from = 0;
    _Unwind_Backtrace(OnFrame, &walk);
  }
}

bool OpenReport() {
  timespec now;
  clock_gettime(CLOCK_REALTIME, &now);
  tm t{};
  gmtime_r(&now.tv_sec, &t);
  char path[4096];
  std::snprintf(path, sizeof path, "%s/crash_%04d%02d%02d-%02d%02d%02d.txt", g_dir.c_str(), t.tm_year + 1900,
                t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
  g_file = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (g_file < 0) return false;
  char name[32] = "";
  pthread_getname_np(pthread_self(), name, sizeof name);
  Add("NHL Legacy crash report\nversion: %s\nsystem: Linux\nonline: %s\n"
      "time (UTC): %04d-%02d-%02d %02d:%02d:%02d.%03ld\nthread: %ld\nthread name: \"%s\"\n",
      g_version, g_online ? "yes" : "no", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec,
      now.tv_nsec / 1000000, syscall(SYS_gettid), name);
  return true;
}

// The guest state of a guest thread. For "Call to invalid or unregistered function"
// last_indirect_target is the address called and the registers are the caller's.
void AddGuest() {
  auto* ts = rex::runtime::ThreadState::Get();
  if (!ts || !ts->context()) return;
  const PPCContext* g = ts->context();
  Add("guest: lr %08X last_indirect_target %08X ctr %08X\n  r1 %08X r3 %08X r4 %08X r5 %08X r6 %08X\n"
      "  r27 %08X r28 %08X r29 %08X r30 %08X r31 %08X\n",
      uint32_t(g->lr), g->last_indirect_target, g->ctr.u32, g->r1.u32, g->r3.u32, g->r4.u32, g->r5.u32, g->r6.u32,
      g->r27.u32, g->r28.u32, g->r29.u32, g->r30.u32, g->r31.u32);
}

void CloseReport() {
  Flush();
  close(g_file);
  g_file = -1;
  static std::atomic<bool> flushed{false};
  pthread_t thread;
  if (pthread_create(&thread, nullptr, [](void*) -> void* {
        rex::FlushLogging();
        flushed = true;
        return nullptr;
      }, nullptr) != 0)
    return;
  pthread_detach(thread);
  const timespec step{0, 10000000};
  for (int i = 0; i < 50 && !flushed; ++i) nanosleep(&step, nullptr);
}

void Report(const char* what, const Registers& registers, const uint64_t* address, const char* access) {
  if (g_busy.exchange(true) || !OpenReport()) return;
  Add("exception: %s at %016llX ", what, (unsigned long long)registers.rip);
  Flush();  // on disk before any call that could fault again
  AddWhere(registers.rip);
  Add("\n");
  if (address) {
    Add("  %s of %016llX", access, (unsigned long long)*address);
    if (g_guest_base && *address >= uintptr_t(g_guest_base) && *address - uintptr_t(g_guest_base) <= 0xFFFFFFFFull)
      Add(" (guest %08llX)", (unsigned long long)(*address - uintptr_t(g_guest_base)));
    Add("\n");
  }
  AddRegisters(registers);
  AddGuest();
  Flush();  // the cause is on disk even if the walk below faults
  AddStack(registers.rip);
  CloseReport();
}

[[noreturn]] void Die(int signal) {
  struct sigaction standard {};
  standard.sa_handler = SIG_DFL;
  sigaction(signal, &standard, nullptr);
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, signal);
  pthread_sigmask(SIG_UNBLOCK, &set, nullptr);
  raise(signal);
  _exit(128 + signal);
}

// Last in the runtime's list: its own handlers (graphics memory, MMIO) didn't take the fault.
bool OnFault(rex::arch::Exception* ex, void*) {
  const auto* c = ex->thread_context();
  const Registers registers{c->rip, c->rax, c->rbx, c->rcx, c->rdx, c->rsi, c->rdi, c->rbp, c->rsp,
                            c->r8,  c->r9,  c->r10, c->r11, c->r12, c->r13, c->r14, c->r15};
  if (ex->code() == rex::arch::Exception::Code::kAccessViolation) {
    using Operation = rex::arch::Exception::AccessViolationOperation;
    const uint64_t address = ex->fault_address();
    const Operation op = ex->access_violation_operation();
    Report("access violation", registers, &address,
           op == Operation::kRead ? "read" : op == Operation::kWrite ? "write" : "access");
    Die(SIGSEGV);
  }
  Report("illegal instruction", registers, nullptr, nullptr);
  Die(SIGILL);
}

void OnSignal(int signal, siginfo_t* info, void* context) {
  const uint64_t address = uint64_t(uintptr_t(info->si_addr));
  Report(signal == SIGABRT  ? "abort() (an assert, std::terminate or a pure virtual call)"
         : signal == SIGBUS ? "bus error"
         : signal == SIGFPE ? "integer divide by zero"
                            : "trap",
         FromSignal(context), signal == SIGBUS ? &address : nullptr, "access");
  Die(signal);
}

// <folder of the game>/logs where the launcher looks; the user's state folder when the game is
// installed where the player cannot write.
std::filesystem::path LogFolder() {
  std::error_code ec;
  const auto here = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / "logs";
  std::filesystem::create_directories(here, ec);
  if (access(here.c_str(), W_OK) == 0) return here;
  const char* state = std::getenv("XDG_STATE_HOME");
  const char* home = std::getenv("HOME");
  const auto there = (state && *state ? std::filesystem::path(state)
                                      : std::filesystem::path(home ? home : "/tmp") / ".local/state") /
                     "nhllegacy" / "logs";
  std::filesystem::create_directories(there, ec);
  return there;
}

}  // namespace

void FormatWhere(uintptr_t pc, char* out, size_t size) { FormatWhereImpl(pc, out, size); }
const wchar_t* ReportDir() { return g_dir_wide.c_str(); }
const char* Version() { return g_version; }
bool Online() { return g_online; }

void Install(uint8_t* guest_base) {
  static bool done = false;
  if (done) return;
  done = true;
  if (const char* v = std::getenv("NHL_CRASH_REPORT"); v && *v == '0') return;
  g_guest_base = guest_base;
  Dl_info info{};
  if (dladdr(reinterpret_cast<void*>(&Install), &info)) g_exe = uintptr_t(info.dli_fbase);
  if (const char* v = std::getenv("NHL_RINKSIDE_VERSION"); v && *v) std::snprintf(g_version, sizeof g_version, "%s", v);
  g_online = std::getenv("NHL_ONLINE") != nullptr;
  const auto folder = LogFolder();
  g_dir = folder.string();
  g_dir_wide = folder.wstring();

  for (const PPCFuncMapping* m = PPCFuncMappings; m->host; ++m)
    g_funcs.push_back({reinterpret_cast<uintptr_t>(m->host), uint32_t(m->guest)});
  std::sort(g_funcs.begin(), g_funcs.end(), [](const Func& a, const Func& b) { return a.host < b.host; });

  // The first walk loads libgcc's unwinder: not in a crashed process.
  _Unwind_Backtrace([](_Unwind_Context*, void*) { return _URC_END_OF_STACK; }, nullptr);

  rex::arch::ExceptionHandler::Install(OnFault, nullptr);
  struct sigaction action {};
  action.sa_sigaction = OnSignal;
  action.sa_flags = SA_SIGINFO | SA_ONSTACK;
  for (int signal : {SIGABRT, SIGBUS, SIGFPE, SIGTRAP}) sigaction(signal, &action, nullptr);

  // Test: NHL_CRASH_TEST=<seconds> runs a game function with no guest memory after that long.
  if (const char* v = std::getenv("NHL_CRASH_TEST"); v && std::atoi(v) > 0) {
    std::thread([seconds = std::atoi(v)] {
      std::this_thread::sleep_for(std::chrono::seconds(seconds));
      static PPCContext ctx{};
      ctx.r1.u64 = 0x70000000;
      PPCFuncMappings[0].host(ctx, reinterpret_cast<uint8_t*>(0x10));
    }).detach();
  }
}

}  // namespace nhl::crash
