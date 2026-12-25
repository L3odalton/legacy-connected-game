// The Win32 calls declared in shared/app/linux/compat (windows.h, winsock2.h).

#include <windows.h>
#include <winsock2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <xcb/xcb.h>

#include "shared/app/linux/resources.h"

namespace {

thread_local DWORD t_error = 0;

DWORD FromErrno(int e) {
  switch (e) {
    case 0: return ERROR_SUCCESS;
    case ENOENT:
    case ENOTDIR: return ERROR_FILE_NOT_FOUND;
    case EACCES:
    case EPERM: return ERROR_ACCESS_DENIED;
    case EEXIST: return ERROR_ALREADY_EXISTS;
    case EBADF: return ERROR_INVALID_HANDLE;
    case EINVAL: return ERROR_INVALID_PARAMETER;
    case EPIPE:
    case ECONNRESET: return ERROR_BROKEN_PIPE;
    default: return ERROR_GEN_FAILURE;
  }
}
BOOL Fail(DWORD error) {
  t_error = error;
  return FALSE;
}

std::string Narrow(const wchar_t* text) { return std::filesystem::path(text).string(); }

struct Handle {
  enum Kind { kFile, kSocket, kMapping, kTimer, kMutex } kind;
  int fd = -1;
  std::string remove;                                 // kFile: deleted on close
  size_t size = 0;                                    // kMapping
  std::atomic<int64_t> due{0};                        // kTimer: CLOCK_MONOTONIC, ns
  explicit Handle(Kind k, int f = -1) : kind(k), fd(f) {}
  ~Handle() {
    if (!remove.empty()) unlink(remove.c_str());
    if (fd >= 0) close(fd);
  }
};
Handle* Get(HANDLE h, Handle::Kind kind) {
  if (!h || h == INVALID_HANDLE_VALUE) return nullptr;
  auto* handle = static_cast<Handle*>(h);
  return handle->kind == kind ? handle : nullptr;
}
// The descriptor to read and write.
int Fd(HANDLE h) {
  if (auto* f = Get(h, Handle::kFile)) return f->fd;
  if (auto* s = Get(h, Handle::kSocket)) return s->fd;
  return -1;
}

int64_t MonotonicNs() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

std::filesystem::path RuntimeDir() {
  const char* dir = std::getenv("XDG_RUNTIME_DIR");
  return dir && *dir ? dir : "/tmp";
}

// Discord's socket, also where its Flatpak and Snap packages put it.
int ConnectPipe(const std::string& name) {
  const auto root = RuntimeDir();
  for (const char* folder : {"", "app/com.discordapp.Discord", "snap.discord"}) {
    const std::string path = (root / folder / name).string();
    sockaddr_un to{};
    to.sun_family = AF_UNIX;
    if (path.size() >= sizeof(to.sun_path)) continue;
    std::memcpy(to.sun_path, path.c_str(), path.size() + 1);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == 0) return fd;
    close(fd);
  }
  errno = ENOENT;
  return -1;
}

// A write to a closed connection returns an error, as on Windows, instead of ending the game.
[[maybe_unused]] const auto g_no_sigpipe = std::signal(SIGPIPE, SIG_IGN);

}  // namespace

DWORD GetLastError() { return t_error; }
void SetLastError(DWORD error) { t_error = error; }

// --- Time, threads, process --------------------------------------------------

void Sleep(DWORD ms) {
  if (!ms) sched_yield();
  else std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}
BOOL QueryPerformanceCounter(LARGE_INTEGER* out) {
  out->QuadPart = MonotonicNs();
  return TRUE;
}
BOOL QueryPerformanceFrequency(LARGE_INTEGER* out) {
  out->QuadPart = 1000000000;
  return TRUE;
}
ULONGLONG GetTickCount64() { return ULONGLONG(MonotonicNs() / 1000000); }
DWORD GetCurrentThreadId() {
  static thread_local const DWORD id = DWORD(syscall(SYS_gettid));
  return id;
}
DWORD GetCurrentProcessId() { return DWORD(getpid()); }

BOOL GetThreadTimes(HANDLE, FILETIME* creation, FILETIME* exit, FILETIME* kernel, FILETIME* user) {
  // The scheduler's clock is exact; the split between user and kernel time is not needed.
  timespec t;
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0) return Fail(FromErrno(errno));
  const uint64_t ticks = (uint64_t(t.tv_sec) * 1000000000 + uint64_t(t.tv_nsec)) / 100;
  *creation = *exit = *kernel = {};
  *user = {DWORD(ticks), DWORD(ticks >> 32)};
  return TRUE;
}
BOOL QueryThreadCycleTime(HANDLE, ULONG64* cycles) {
  timespec t;
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0) return Fail(FromErrno(errno));
  *cycles = ULONG64(t.tv_sec) * 1000000000 + ULONG64(t.tv_nsec);
  return TRUE;
}

void ExitProcess(UINT code) {
  std::fflush(nullptr);
  _exit(int(code));
}
BOOL TerminateProcess(HANDLE, UINT code) { _exit(int(code)); }

BOOL SetEnvironmentVariableW(const wchar_t* name, const char* value) {
  const std::string key = Narrow(name);
  return (value ? setenv(key.c_str(), value, 1) : unsetenv(key.c_str())) == 0;
}
BOOL SetEnvironmentVariableW(const wchar_t* name, const wchar_t* value) {
  if (!value) return SetEnvironmentVariableW(name, static_cast<const char*>(nullptr));
  return SetEnvironmentVariableW(name, Narrow(value).c_str());
}

wchar_t* GetCommandLineW() {
  static wchar_t none[1] = {};
  return none;
}
wchar_t** CommandLineToArgvW(const wchar_t*, int* argc) {
  static std::vector<std::wstring> args;
  static std::vector<wchar_t*> pointers;
  if (args.empty()) {
    std::ifstream file("/proc/self/cmdline", std::ios::binary);
    for (std::string arg; std::getline(file, arg, '\0');) args.push_back(std::filesystem::path(arg).wstring());
    for (auto& arg : args) pointers.push_back(arg.data());
    pointers.push_back(nullptr);
  }
  *argc = int(args.size());
  return pointers.data();
}

// The desktop's own way to hold off the lock screen and sleep. It lasts as long as the session bus
// connection that asked, so until the game ends.
EXECUTION_STATE SetThreadExecutionState(EXECUTION_STATE) {
  static std::once_flag once;
  std::call_once(once, [] {
    std::thread([] {
      GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
      if (!bus) return;
      if (GVariant* reply = g_dbus_connection_call_sync(
              bus, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver",
              "Inhibit", g_variant_new("(ss)", "NHL Legacy", "Playing"), nullptr, G_DBUS_CALL_FLAGS_NONE, 3000,
              nullptr, nullptr))
        g_variant_unref(reply);
      // Kept: closing the connection ends the inhibition.
    }).detach();
  });
  return ES_CONTINUOUS;
}

// --- Handles -----------------------------------------------------------------

HANDLE CreateFileA(const char* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES*, DWORD, DWORD flags, HANDLE) {
  constexpr std::string_view kPipe = "\\\\.\\pipe\\";
  if (std::string_view(path).starts_with(kPipe)) {
    const int fd = ConnectPipe(path + kPipe.size());
    if (fd >= 0) return new Handle(Handle::kSocket, fd);
    Fail(FromErrno(errno));
    return INVALID_HANDLE_VALUE;
  }
  const int mode = access & GENERIC_WRITE ? (access & GENERIC_READ ? O_RDWR : O_WRONLY) : O_RDONLY;
  const int fd = open(path, mode | O_CLOEXEC);
  if (fd < 0) {
    Fail(FromErrno(errno));
    return INVALID_HANDLE_VALUE;
  }
  // No sharing: refused while someone else has the file open. A write lease is granted only to
  // the sole opener; a file system without leases doesn't check.
  if (!share) {
    if (fcntl(fd, F_SETLEASE, F_WRLCK) == 0) {
      fcntl(fd, F_SETLEASE, F_UNLCK);
    } else if (errno == EAGAIN) {
      close(fd);
      Fail(ERROR_SHARING_VIOLATION);
      return INVALID_HANDLE_VALUE;
    }
  }
  if (flags & FILE_FLAG_SEQUENTIAL_SCAN) posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
  auto* handle = new Handle(Handle::kFile, fd);
  if (flags & FILE_FLAG_DELETE_ON_CLOSE) handle->remove = path;
  return handle;
}
HANDLE CreateFileW(const char* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES* security, DWORD disposition,
                   DWORD flags, HANDLE model) {
  return CreateFileA(path, access, share, security, disposition, flags, model);
}
HANDLE CreateFileW(const wchar_t* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES* security, DWORD disposition,
                   DWORD flags, HANDLE model) {
  return CreateFileA(Narrow(path).c_str(), access, share, security, disposition, flags, model);
}

BOOL ReadFile(HANDLE file, void* to, DWORD size, DWORD* read, void*) {
  *read = 0;
  ssize_t n;
  do n = ::read(Fd(file), to, size);
  while (n < 0 && errno == EINTR);
  if (n < 0) return Fail(FromErrno(errno));
  if (n == 0 && size && Get(file, Handle::kSocket)) return Fail(ERROR_BROKEN_PIPE);
  *read = DWORD(n);
  return TRUE;
}
BOOL WriteFile(HANDLE file, const void* from, DWORD size, DWORD* written, void*) {
  *written = 0;
  while (*written < size) {
    const ssize_t n = ::write(Fd(file), static_cast<const char*>(from) + *written, size - *written);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return Fail(FromErrno(errno));
    *written += DWORD(n);
  }
  return TRUE;
}
BOOL PeekNamedPipe(HANDLE pipe, void* to, DWORD size, DWORD* read, DWORD* available, DWORD*) {
  auto* s = Get(pipe, Handle::kSocket);
  if (!s) return Fail(ERROR_INVALID_HANDLE);
  char byte;
  const ssize_t n = recv(s->fd, size ? to : &byte, size ? size : 1, MSG_PEEK | MSG_DONTWAIT);
  if (n == 0) return Fail(ERROR_BROKEN_PIPE);
  if (n < 0 && errno != EAGAIN && errno != EINTR) return Fail(FromErrno(errno));
  if (read) *read = size && n > 0 ? DWORD(n) : 0;
  if (available) {
    int waiting = 0;
    ioctl(s->fd, FIONREAD, &waiting);
    *available = DWORD(waiting);
  }
  return TRUE;
}

BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER* size) {
  struct stat s;
  if (fstat(Fd(file), &s) != 0) return Fail(FromErrno(errno));
  size->QuadPart = s.st_size;
  return TRUE;
}

namespace {
std::mutex g_views_mutex;
std::map<const void*, size_t>& Views() {
  static std::map<const void*, size_t> views;
  return views;
}
}  // namespace

HANDLE CreateFileMappingW(HANDLE file, SECURITY_ATTRIBUTES*, DWORD, DWORD, DWORD, const wchar_t*) {
  LARGE_INTEGER size;
  if (!GetFileSizeEx(file, &size) || !size.QuadPart) return nullptr;
  const int fd = fcntl(Fd(file), F_DUPFD_CLOEXEC, 0);
  if (fd < 0) {
    Fail(FromErrno(errno));
    return nullptr;
  }
  auto* mapping = new Handle(Handle::kMapping, fd);
  mapping->size = size_t(size.QuadPart);
  return mapping;
}
void* MapViewOfFile(HANDLE mapping, DWORD, DWORD, DWORD, SIZE_T) {
  auto* m = Get(mapping, Handle::kMapping);
  if (!m) return nullptr;
  void* at = mmap(nullptr, m->size, PROT_READ, MAP_PRIVATE, m->fd, 0);
  if (at == MAP_FAILED) {
    Fail(FromErrno(errno));
    return nullptr;
  }
  std::lock_guard lock(g_views_mutex);
  Views()[at] = m->size;
  return at;
}
BOOL UnmapViewOfFile(const void* view) {
  std::lock_guard lock(g_views_mutex);
  const auto it = Views().find(view);
  if (it == Views().end()) return Fail(ERROR_INVALID_ADDRESS);
  munmap(const_cast<void*>(it->first), it->second);
  Views().erase(it);
  return TRUE;
}

// A named mutex is a lock file: closed, and so released, when the process ends.
HANDLE CreateMutexW(SECURITY_ATTRIBUTES*, BOOL owner, const wchar_t* name) {
  std::string file = name ? Narrow(name) : "mutex-" + std::to_string(getpid());
  for (char& c : file)
    if (c == '\\' || c == '/') c = '-';
  const int fd = open((RuntimeDir() / (file + ".lock")).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0) {
    Fail(FromErrno(errno));
    return nullptr;
  }
  t_error = ERROR_SUCCESS;
  if (owner && flock(fd, LOCK_EX | LOCK_NB) != 0) t_error = ERROR_ALREADY_EXISTS;
  return new Handle(Handle::kMutex, fd);
}
BOOL ReleaseMutex(HANDLE mutex) {
  auto* m = Get(mutex, Handle::kMutex);
  return m && flock(m->fd, LOCK_UN) == 0;
}

HANDLE CreateWaitableTimerExW(SECURITY_ATTRIBUTES*, const wchar_t*, DWORD, DWORD) {
  return new Handle(Handle::kTimer);
}
BOOL SetWaitableTimerEx(HANDLE timer, const LARGE_INTEGER* due, LONG, void*, void*, void*, ULONG) {
  auto* t = Get(timer, Handle::kTimer);
  if (!t || due->QuadPart > 0) return Fail(ERROR_INVALID_PARAMETER);  // relative times only
  t->due = MonotonicNs() - due->QuadPart * 100;
  return TRUE;
}

DWORD WaitForSingleObject(HANDLE handle, DWORD ms) {
  if (auto* t = Get(handle, Handle::kTimer)) {
    // The kernel rounds a thread's sleeps up by its timer slack, 50 us by default.
    static thread_local const int slack = prctl(PR_SET_TIMERSLACK, 1UL, 0UL, 0UL, 0UL);
    (void)slack;
    const int64_t due = t->due, limit = ms == INFINITE ? INT64_MAX : MonotonicNs() + int64_t(ms) * 1000000;
    const int64_t until = std::min(due, limit);
    const timespec at{time_t(until / 1000000000), long(until % 1000000000)};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &at, nullptr) == EINTR) {
    }
    return due <= limit ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
  }
  if (auto* m = Get(handle, Handle::kMutex)) {
    const int64_t limit = ms == INFINITE ? INT64_MAX : MonotonicNs() + int64_t(ms) * 1000000;
    while (flock(m->fd, LOCK_EX | LOCK_NB) != 0) {
      if (errno != EWOULDBLOCK && errno != EINTR) return WAIT_FAILED;
      if (MonotonicNs() >= limit) return WAIT_TIMEOUT;
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return WAIT_OBJECT_0;
  }
  Fail(ERROR_INVALID_HANDLE);
  return WAIT_FAILED;
}

BOOL CloseHandle(HANDLE handle) {
  if (!handle || handle == INVALID_HANDLE_VALUE) return Fail(ERROR_INVALID_HANDLE);
  delete static_cast<Handle*>(handle);
  return TRUE;
}

DWORD GetFileAttributesA(const char* path) {
  struct stat s;
  if (stat(path, &s) == 0) return S_ISDIR(s.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
  Fail(FromErrno(errno));
  return INVALID_FILE_ATTRIBUTES;
}
DWORD GetFileAttributesW(const wchar_t* path) { return GetFileAttributesA(Narrow(path).c_str()); }
BOOL MoveFileExA(const char* from, const char* to, DWORD flags) {
  if (!(flags & MOVEFILE_REPLACE_EXISTING)) {
    if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0) return TRUE;
    if (errno != EINVAL) return Fail(FromErrno(errno));  // EINVAL: not on this file system
    if (access(to, F_OK) == 0) return Fail(ERROR_ALREADY_EXISTS);
  }
  return rename(from, to) == 0 || Fail(FromErrno(errno));
}
BOOL DeleteFileW(const char* path) { return unlink(path) == 0 || Fail(FromErrno(errno)); }

// --- Memory ------------------------------------------------------------------

namespace {
const size_t kPage = size_t(sysconf(_SC_PAGESIZE));

// How many of `count` pages from `page` on can be read. The kernel copies one byte of each and
// stops at the first it may not read: one system call, no fault, no look at /proc/self/maps.
size_t ReadablePages(uintptr_t page, size_t count) {
  std::array<char, 16> bytes;
  std::array<iovec, 16> remote;
  count = std::min(count, remote.size());
  for (size_t i = 0; i < count; ++i) remote[i] = {reinterpret_cast<void*>(page + i * kPage), 1};
  const iovec local{bytes.data(), count};
  const ssize_t n = process_vm_readv(getpid(), &local, 1, remote.data(), count, 0);
  return n > 0 ? size_t(n) : 0;
}
}  // namespace

SIZE_T VirtualQuery(const void* address, MEMORY_BASIC_INFORMATION* out, SIZE_T) {
  constexpr uintptr_t kUserEnd = uintptr_t(1) << 47;
  const uintptr_t page = uintptr_t(address) & ~(kPage - 1);
  if (page >= kUserEnd) {
    Fail(ERROR_INVALID_PARAMETER);
    return 0;
  }
  const size_t readable = ReadablePages(page, std::min<uintptr_t>(16, (kUserEnd - page) / kPage));
  *out = {};
  out->BaseAddress = out->AllocationBase = reinterpret_cast<void*>(page);
  out->RegionSize = std::max<size_t>(1, readable) * kPage;
  out->State = readable ? MEM_COMMIT : MEM_RESERVE;
  out->Protect = readable ? PAGE_READWRITE : PAGE_NOACCESS;
  return sizeof(*out);
}

BOOL VirtualProtect(void* address, SIZE_T size, DWORD protect, DWORD* old) {
  const uintptr_t first = uintptr_t(address) & ~(kPage - 1);
  const uintptr_t end = (uintptr_t(address) + size + kPage - 1) & ~(kPage - 1);
  // What it was, from the line of the map that holds the address.
  int before = -1;
  if (FILE* maps = std::fopen("/proc/self/maps", "re")) {
    char line[512];
    while (before < 0 && std::fgets(line, sizeof(line), maps)) {
      unsigned long from = 0, to = 0;
      char mode[5] = {};
      if (std::sscanf(line, "%lx-%lx %4s", &from, &to, mode) == 3 && first >= from && first < to)
        before = (mode[0] == 'r' ? PROT_READ : 0) | (mode[1] == 'w' ? PROT_WRITE : 0) | (mode[2] == 'x' ? PROT_EXEC : 0);
    }
    std::fclose(maps);
  }
  if (before < 0) return Fail(ERROR_INVALID_ADDRESS);
  int now;
  switch (protect) {
    case PAGE_NOACCESS: now = PROT_NONE; break;
    case PAGE_READONLY: now = PROT_READ; break;
    case PAGE_READWRITE: now = PROT_READ | PROT_WRITE; break;
    case PAGE_EXECUTE_READ: now = PROT_READ | PROT_EXEC; break;
    case PAGE_EXECUTE_READWRITE: now = PROT_READ | PROT_WRITE | PROT_EXEC; break;
    default: return Fail(ERROR_INVALID_PARAMETER);
  }
  if (mprotect(reinterpret_cast<void*>(first), end - first, now) != 0) return Fail(FromErrno(errno));
  *old = before & PROT_EXEC ? (before & PROT_WRITE ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ)
         : before & PROT_WRITE ? PAGE_READWRITE
         : before & PROT_READ  ? PAGE_READONLY
                               : PAGE_NOACCESS;
  return TRUE;
}

BOOL ReadProcessMemory(HANDLE, const void* from, void* to, SIZE_T size, SIZE_T* read) {
  const iovec local{to, size}, remote{const_cast<void*>(from), size};
  const ssize_t n = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
  if (read) *read = n > 0 ? size_t(n) : 0;
  return n >= 0 && size_t(n) == size ? TRUE : Fail(ERROR_INVALID_ADDRESS);
}

// --- Modules and resources ---------------------------------------------------

HMODULE GetModuleHandleA(const char* name) {
  if (!name) return dlopen(nullptr, RTLD_NOW);
  std::string file = "lib" + std::string(name);
  if (file.ends_with(".dll")) file.resize(file.size() - 4);
  return dlopen((file + ".so").c_str(), RTLD_NOW | RTLD_NOLOAD);
}
HMODULE GetModuleHandleW(const wchar_t* name) { return GetModuleHandleA(name ? Narrow(name).c_str() : nullptr); }
void* GetProcAddress(HMODULE module, const char* name) { return dlsym(module, name); }

DWORD GetModuleFileNameW(HMODULE, wchar_t* path, DWORD size) {
  std::error_code ec;
  const std::wstring exe = std::filesystem::read_symlink("/proc/self/exe", ec).wstring();
  if (ec || !size) return 0;
  const size_t n = std::min<size_t>(exe.size(), size - 1);
  wmemcpy(path, exe.data(), n);
  path[n] = 0;
  return DWORD(n);
}

HRSRC FindResourceW(HMODULE, LPCWSTR name, LPCWSTR) {
  const bool number = uintptr_t(name) <= 0xFFFF;
  const std::string key = number ? std::to_string(uintptr_t(name)) : Narrow(name);
  for (const auto* r = nhl_resources; r->name; ++r)
    if (strcasecmp(r->name, key.c_str()) == 0) return r;
  Fail(ERROR_FILE_NOT_FOUND);
  return nullptr;
}
void* LockResource(HGLOBAL resource) {
  return resource ? const_cast<uint8_t*>(static_cast<const NhlResource*>(resource)->begin) : nullptr;
}
DWORD SizeofResource(HMODULE, HRSRC resource) {
  const auto* r = static_cast<const NhlResource*>(resource);
  return r ? DWORD(r->end - r->begin) : 0;
}

// --- Text --------------------------------------------------------------------

int MultiByteToWideChar(UINT page, DWORD flags, const char* from, int size, wchar_t* to, int room) {
  if (size < 0) size = int(std::strlen(from)) + 1;
  int n = 0;
  auto put = [&](uint32_t c) {
    if (room && n >= room) return false;
    if (room) to[n] = wchar_t(c);
    ++n;
    return true;
  };
  for (int i = 0; i < size;) {
    const uint8_t c = uint8_t(from[i]);
    uint32_t code = c;
    int more = 0;
    if (page == CP_UTF8 && c >= 0x80) {
      more = c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : -1;
      code = more > 0 ? c & (0x3Fu >> more) : 0xFFFD;
      for (int k = 1; k <= more; ++k) {
        if (i + k >= size || (uint8_t(from[i + k]) & 0xC0) != 0x80) {
          more = -1;
          break;
        }
        code = code << 6 | (uint8_t(from[i + k]) & 0x3F);
      }
      if ((more == 2 && (code < 0x800 || (code >= 0xD800 && code < 0xE000))) ||
          (more == 3 && (code < 0x10000 || code > 0x10FFFF)))
        more = -1;
      if (more < 0) {
        if (flags & MB_ERR_INVALID_CHARS) return 0;
        code = 0xFFFD;
        more = 0;
      }
    } else if (page == 1252 && c >= 0x80 && c < 0xA0) {
      static constexpr uint16_t kHigh[32] = {0x20AC, 0x81,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                             0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D,   0x017D, 0x8F,
                                             0x90,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                             0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D,   0x017E, 0x0178};
      code = kHigh[c - 0x80];
    }
    if (!put(code)) return 0;
    i += 1 + more;
  }
  return n;
}

// --- Keyboard and window -----------------------------------------------------

namespace {

// Our own connection to the X server the game's window is on (XWayland included). XCB, not Xlib:
// an error, such as a window that is gone, comes back with the reply instead of ending the game.
class Display {
 public:
  static Display& Instance() {
    static Display* display = new Display;  // threads may ask until the very end
    return *display;
  }

  bool Down(int key) {
    std::lock_guard lock(mutex_);
    if (!connection_) return false;
    const auto now = std::chrono::steady_clock::now();
    if (now - keys_at_ > std::chrono::milliseconds(4)) {
      keys_at_ = now;
      const auto keys = xcb_query_keymap(connection_);
      const auto pointer = xcb_query_pointer(connection_, root_);
      if (Reply<xcb_query_keymap_reply_t> r{xcb_query_keymap_reply(connection_, keys, nullptr)})
        std::copy_n(r->keys, down_.size(), down_.begin());
      if (Reply<xcb_query_pointer_reply_t> r{xcb_query_pointer_reply(connection_, pointer, nullptr)})
        buttons_ = r->mask;
    }
    switch (key) {
      case VK_LBUTTON: return buttons_ & XCB_BUTTON_MASK_1;
      case VK_MBUTTON: return buttons_ & XCB_BUTTON_MASK_2;
      case VK_RBUTTON: return buttons_ & XCB_BUTTON_MASK_3;
      // The core protocol's state has no bits for the buttons beyond the fifth.
      case VK_XBUTTON1:
      case VK_XBUTTON2: return false;
      case VK_SHIFT: return Sym(0xFFE1) || Sym(0xFFE2);
      case VK_CONTROL: return Sym(0xFFE3) || Sym(0xFFE4);
      case VK_MENU: return Sym(0xFFE9) || Sym(0xFFEA) || Sym(0xFE03);
      case VK_RMENU: return Sym(0xFFEA) || Sym(0xFE03);
      default: return Sym(KeySym(key));
    }
  }

  // The window that has the focus and the process it belongs to; 0 without one.
  std::pair<xcb_window_t, uint32_t> Focus() {
    std::lock_guard lock(mutex_);
    if (!connection_) return {};
    const auto now = std::chrono::steady_clock::now();
    if (now - focus_at_ < std::chrono::milliseconds(20)) return focus_;
    focus_at_ = now;
    focus_ = {};
    Reply<xcb_get_input_focus_reply_t> focus{
        xcb_get_input_focus_reply(connection_, xcb_get_input_focus(connection_), nullptr)};
    xcb_window_t window = focus ? focus->focus : 0;
    // The focus may be on a child; the process id is on the top level window.
    for (int i = 0; i < 16 && window > XCB_INPUT_FOCUS_POINTER_ROOT && window != root_; ++i) {
      Reply<xcb_get_property_reply_t> pid{xcb_get_property_reply(
          connection_, xcb_get_property(connection_, 0, window, pid_atom_, XCB_ATOM_CARDINAL, 0, 1), nullptr)};
      if (pid && xcb_get_property_value_length(pid.get()) == 4) {
        focus_ = {window, *static_cast<uint32_t*>(xcb_get_property_value(pid.get()))};
        break;
      }
      Reply<xcb_query_tree_reply_t> tree{
          xcb_query_tree_reply(connection_, xcb_query_tree(connection_, window), nullptr)};
      window = tree ? tree->parent : 0;
    }
    return focus_;
  }

 private:
  struct Free {
    void operator()(void* p) const { std::free(p); }
  };
  template <typename T>
  using Reply = std::unique_ptr<T, Free>;

  Display() {
    connection_ = xcb_connect(nullptr, nullptr);
    if (xcb_connection_has_error(connection_)) {
      xcb_disconnect(connection_);
      connection_ = nullptr;
      return;
    }
    const xcb_setup_t* setup = xcb_get_setup(connection_);
    root_ = xcb_setup_roots_iterator(setup).data->root;
    constexpr std::string_view kPid = "_NET_WM_PID";
    if (Reply<xcb_intern_atom_reply_t> atom{xcb_intern_atom_reply(
            connection_, xcb_intern_atom(connection_, 0, uint16_t(kPid.size()), kPid.data()), nullptr)})
      pid_atom_ = atom->atom;
    // Which key gives which symbol, as at the start of the game.
    first_ = setup->min_keycode;
    const uint8_t count = uint8_t(setup->max_keycode - first_ + 1);
    if (Reply<xcb_get_keyboard_mapping_reply_t> map{xcb_get_keyboard_mapping_reply(
            connection_, xcb_get_keyboard_mapping(connection_, first_, count), nullptr)}) {
      const xcb_keysym_t* syms = xcb_get_keyboard_mapping_keysyms(map.get());
      for (unsigned key = 0; key < count; ++key)
        for (unsigned i = 0; i < std::min<unsigned>(2, map->keysyms_per_keycode); ++i)
          codes_.emplace(syms[key * map->keysyms_per_keycode + i], uint8_t(first_ + key));
    }
  }

  bool Sym(uint32_t sym) const {
    const auto it = codes_.find(sym);
    return it != codes_.end() && (down_[it->second / 8] >> (it->second % 8) & 1);
  }

  static uint32_t KeySym(int key) {
    if (key >= 'A' && key <= 'Z') return uint32_t(key - 'A' + 'a');
    if (key >= '0' && key <= '9') return uint32_t(key);
    if (key >= VK_F1 && key <= VK_F12) return uint32_t(0xFFBE + key - VK_F1);
    switch (key) {
      case VK_BACK: return 0xFF08;
      case VK_TAB: return 0xFF09;
      case VK_RETURN: return 0xFF0D;
      case VK_PAUSE: return 0xFF13;
      case VK_CAPITAL: return 0xFFE5;
      case VK_ESCAPE: return 0xFF1B;
      case VK_SPACE: return 0x20;
      case VK_PRIOR: return 0xFF55;
      case VK_NEXT: return 0xFF56;
      case VK_END: return 0xFF57;
      case VK_HOME: return 0xFF50;
      case VK_LEFT: return 0xFF51;
      case VK_UP: return 0xFF52;
      case VK_RIGHT: return 0xFF53;
      case VK_DOWN: return 0xFF54;
      case VK_INSERT: return 0xFF63;
      case VK_DELETE: return 0xFFFF;
      case VK_LSHIFT: return 0xFFE1;
      case VK_RSHIFT: return 0xFFE2;
      case VK_LCONTROL: return 0xFFE3;
      case VK_RCONTROL: return 0xFFE4;
      case VK_LMENU: return 0xFFE9;
      default: return 0;
    }
  }

  std::mutex mutex_;
  xcb_connection_t* connection_ = nullptr;
  xcb_window_t root_ = 0;
  xcb_atom_t pid_atom_ = 0;
  unsigned first_ = 0;
  std::map<uint32_t, uint8_t> codes_;
  std::array<uint8_t, 32> down_{};
  uint32_t buttons_ = 0;
  std::chrono::steady_clock::time_point keys_at_{}, focus_at_{};
  std::pair<xcb_window_t, uint32_t> focus_{};
};

}  // namespace

SHORT GetAsyncKeyState(int key) { return Display::Instance().Down(key) ? SHORT(0x8000) : SHORT(0); }
HWND GetForegroundWindow() { return reinterpret_cast<HWND>(uintptr_t(Display::Instance().Focus().first)); }
DWORD GetWindowThreadProcessId(HWND window, DWORD* pid) {
  const auto focus = Display::Instance().Focus();
  const bool known = window && uintptr_t(window) == focus.first;
  if (pid) *pid = known ? focus.second : 0;
  return known ? 1 : 0;
}

// Every joystick or gamepad the kernel knows, by its USB or Bluetooth ids.
UINT GetRawInputDeviceList(RAWINPUTDEVICELIST* list, UINT* count, UINT) {
  std::vector<uintptr_t> pads;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator("/sys/class/input", ec)) {
    if (!entry.path().filename().string().starts_with("js")) continue;
    auto id = [&](const char* name) {
      unsigned value = 0;
      std::ifstream(entry.path() / "device/id" / name) >> std::hex >> value;
      return value;
    };
    pads.push_back(uintptr_t(id("vendor")) << 16 | id("product"));
  }
  if (!list) {
    *count = UINT(pads.size());
    return 0;
  }
  const UINT n = std::min(*count, UINT(pads.size()));
  for (UINT i = 0; i < n; ++i) list[i] = {reinterpret_cast<HANDLE>(pads[i]), RIM_TYPEHID};
  *count = n;
  return n;
}
UINT GetRawInputDeviceInfoW(HANDLE device, UINT, void* data, UINT*) {
  auto* info = static_cast<RID_DEVICE_INFO*>(data);
  info->dwType = RIM_TYPEHID;
  info->hid = {DWORD(uintptr_t(device) >> 16), DWORD(uintptr_t(device) & 0xFFFF), 0, 1, 5};
  return sizeof(*info);
}

// --- Sockets -----------------------------------------------------------------

namespace {
thread_local int t_socket_error = 0;
}
void WSASetLastError(int error) {
  t_socket_error = error;
  errno = 0;
}
int WSAGetLastError() {
  if (const int stored = std::exchange(t_socket_error, 0)) return stored;
  switch (errno) {
    case 0: return 0;
    case EINTR: return WSAEINTR;
    case EACCES:
    case EPERM: return WSAEACCES;
    case EINVAL: return WSAEINVAL;
    case EAGAIN: return WSAEWOULDBLOCK;
    case EINPROGRESS: return WSAEWOULDBLOCK;  // what Winsock says for a connect that goes on
    case EALREADY: return WSAEALREADY;
    case EBADF:
    case ENOTSOCK: return WSAENOTSOCK;
    case EMSGSIZE: return WSAEMSGSIZE;
    case EADDRINUSE: return WSAEADDRINUSE;
    case EADDRNOTAVAIL: return WSAEADDRNOTAVAIL;
    case ENETUNREACH: return WSAENETUNREACH;
    case ECONNABORTED: return WSAECONNABORTED;
    case EPIPE:
    case ECONNRESET: return WSAECONNRESET;
    case ENOBUFS:
    case ENOMEM: return WSAENOBUFS;
    case EISCONN: return WSAEISCONN;
    case ENOTCONN: return WSAENOTCONN;
    case ETIMEDOUT: return WSAETIMEDOUT;
    case ECONNREFUSED: return WSAECONNREFUSED;
    case EHOSTUNREACH: return WSAEHOSTUNREACH;
    default: return WSAEINVAL;
  }
}
