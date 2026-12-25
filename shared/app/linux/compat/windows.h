// The small part of Win32 the game's sources use, for the native Linux build. Only that build
// has this directory on its include path, so the sources keep their Windows code as it is.
// Implemented in shared/app/linux/win32.cpp. A call that has no counterpart fails the way the
// caller already handles on Windows.
#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <unistd.h>
#include <wchar.h>

using BOOL = int;
using BYTE = uint8_t;
using WORD = uint16_t;
using USHORT = uint16_t;
using SHORT = int16_t;
using INT = int;
using UINT = unsigned int;
using LONG = int32_t;
using DWORD = uint32_t;
using ULONG = uint32_t;
using LONGLONG = int64_t;
using ULONGLONG = uint64_t;
using ULONG64 = uint64_t;
using DWORD64 = uint64_t;
using SIZE_T = size_t;
using LPARAM = intptr_t;
using WPARAM = uintptr_t;
using LPVOID = void*;
using LPCVOID = const void*;
using LPCWSTR = const wchar_t*;
using LPCSTR = const char*;
using HRESULT = int32_t;
using HANDLE = void*;
using HMODULE = void*;
using HINSTANCE = void*;
using HRSRC = const void*;
using HGLOBAL = const void*;
using HWND = struct HWND__*;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#define WINAPI
#define CALLBACK
#define MAX_PATH 260
#define INFINITE 0xFFFFFFFFu
#define INVALID_HANDLE_VALUE (reinterpret_cast<HANDLE>(intptr_t(-1)))
#define SUCCEEDED(hr) (HRESULT(hr) >= 0)
#define FAILED(hr) (HRESULT(hr) < 0)
#define MAKEWORD(a, b) (WORD(BYTE(a) | (WORD(BYTE(b)) << 8)))
#define MAKEINTRESOURCEW(i) (reinterpret_cast<LPCWSTR>(uintptr_t(WORD(i))))

// libstdc++ defines __try as try. A fault is not caught here as on Windows.
#include <exception>
#define __except(filter) catch (...)

inline constexpr HRESULT S_OK = 0;
inline constexpr HRESULT E_FAIL = HRESULT(0x80004005u);
inline constexpr HRESULT E_INVALIDARG = HRESULT(0x80070057u);
inline constexpr HRESULT RPC_E_CHANGED_MODE = HRESULT(0x80010106u);

union LARGE_INTEGER {
  struct {
    DWORD LowPart;
    LONG HighPart;
  };
  LONGLONG QuadPart;
};
struct FILETIME {
  DWORD dwLowDateTime, dwHighDateTime;
};
struct RECT {
  LONG left, top, right, bottom;
};
struct SECURITY_ATTRIBUTES;

inline constexpr DWORD ERROR_SUCCESS = 0, ERROR_FILE_NOT_FOUND = 2, ERROR_ACCESS_DENIED = 5,
                       ERROR_INVALID_HANDLE = 6, ERROR_GEN_FAILURE = 31,
                       ERROR_SHARING_VIOLATION = 32, ERROR_INVALID_PARAMETER = 87,
                       ERROR_BROKEN_PIPE = 109, ERROR_ALREADY_EXISTS = 183,
                       ERROR_INVALID_ADDRESS = 487;
DWORD GetLastError();
void SetLastError(DWORD error);

// --- C runtime ---------------------------------------------------------------
inline uint32_t _byteswap_ulong(uint32_t v) { return __builtin_bswap32(v); }
inline uint16_t _byteswap_ushort(uint16_t v) { return __builtin_bswap16(v); }
inline uint64_t _byteswap_uint64(uint64_t v) { return __builtin_bswap64(v); }
inline int _stricmp(const char* a, const char* b) { return strcasecmp(a, b); }
inline int _strnicmp(const char* a, const char* b, size_t n) { return strncasecmp(a, b, n); }
#ifndef __declspec
#define __declspec(attribute) __attribute__((attribute))
#endif
inline int _wtoi(const wchar_t* text) { return int(wcstol(text, nullptr, 10)); }
inline int _wcsicmp(const wchar_t* a, const wchar_t* b) { return wcscasecmp(a, b); }
inline int _getpid() { return getpid(); }
// An empty value removes the variable, as on Windows.
inline int _putenv_s(const char* name, const char* value) {
  return *value ? setenv(name, value, 1) : unsetenv(name);
}
inline int fopen_s(FILE** file, const char* path, const char* mode) {
  *file = std::fopen(path, mode);
  return *file ? 0 : errno;
}
using __time64_t = time_t;
inline int _localtime64_s(tm* out, const __time64_t* t) { return localtime_r(t, out) ? 0 : EINVAL; }
inline int _gmtime64_s(tm* out, const __time64_t* t) { return gmtime_r(t, out) ? 0 : EINVAL; }
inline __time64_t _mkgmtime64(tm* t) { return timegm(t); }

// --- Time, threads, process --------------------------------------------------
void Sleep(DWORD ms);
BOOL QueryPerformanceCounter(LARGE_INTEGER* out);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* out);
ULONGLONG GetTickCount64();
DWORD GetCurrentThreadId();
DWORD GetCurrentProcessId();
inline HANDLE GetCurrentThread() { return reinterpret_cast<HANDLE>(intptr_t(-2)); }
inline HANDLE GetCurrentProcess() { return reinterpret_cast<HANDLE>(intptr_t(-1)); }
// Both for the calling thread only.
BOOL GetThreadTimes(HANDLE thread, FILETIME* creation, FILETIME* exit, FILETIME* kernel, FILETIME* user);
BOOL QueryThreadCycleTime(HANDLE thread, ULONG64* cycles);  // nanoseconds of CPU time
[[noreturn]] void ExitProcess(UINT code);
// The game only ever ends itself: no exit handlers run.
[[noreturn]] BOOL TerminateProcess(HANDLE process, UINT code);
BOOL SetEnvironmentVariableW(const wchar_t* name, const wchar_t* value);
BOOL SetEnvironmentVariableW(const wchar_t* name, const char* value);
wchar_t* GetCommandLineW();
wchar_t** CommandLineToArgvW(const wchar_t* line, int* argc);

using EXECUTION_STATE = DWORD;
inline constexpr DWORD ES_SYSTEM_REQUIRED = 1, ES_DISPLAY_REQUIRED = 2, ES_CONTINUOUS = 0x80000000u;
EXECUTION_STATE SetThreadExecutionState(EXECUTION_STATE state);

// --- Handles -----------------------------------------------------------------
inline constexpr DWORD GENERIC_READ = 0x80000000u, GENERIC_WRITE = 0x40000000u, DELETE = 0x00010000u;
inline constexpr DWORD FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2, FILE_SHARE_DELETE = 4;
inline constexpr DWORD OPEN_EXISTING = 3;
inline constexpr DWORD FILE_ATTRIBUTE_NORMAL = 0x80, FILE_FLAG_SEQUENTIAL_SCAN = 0x08000000u,
                       FILE_FLAG_DELETE_ON_CLOSE = 0x04000000u;
inline constexpr DWORD SECURITY_SQOS_PRESENT = 0x00100000u, SECURITY_IDENTIFICATION = 0x00010000u;
inline constexpr DWORD FILE_ATTRIBUTE_DIRECTORY = 0x10;
inline constexpr DWORD INVALID_FILE_ATTRIBUTES = 0xFFFFFFFFu;
inline constexpr DWORD MOVEFILE_REPLACE_EXISTING = 1, MOVEFILE_WRITE_THROUGH = 8;
inline constexpr DWORD FILE_MAP_READ = 4;
inline constexpr DWORD WAIT_OBJECT_0 = 0, WAIT_ABANDONED = 0x80, WAIT_TIMEOUT = 258, WAIT_FAILED = 0xFFFFFFFFu;
inline constexpr DWORD CREATE_WAITABLE_TIMER_HIGH_RESOLUTION = 2, TIMER_ALL_ACCESS = 0x1F0003;

// Existing files, and \\.\pipe\<name> as the socket <name> in the user's runtime directory.
HANDLE CreateFileA(const char* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES*, DWORD disposition,
                   DWORD flags, HANDLE);
HANDLE CreateFileW(const char* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES*, DWORD disposition,
                   DWORD flags, HANDLE);
HANDLE CreateFileW(const wchar_t* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES*, DWORD disposition,
                   DWORD flags, HANDLE);
BOOL ReadFile(HANDLE file, void* to, DWORD size, DWORD* read, void*);
BOOL WriteFile(HANDLE file, const void* from, DWORD size, DWORD* written, void*);
BOOL PeekNamedPipe(HANDLE pipe, void* to, DWORD size, DWORD* read, DWORD* available, DWORD* left);
BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER* size);
HANDLE CreateFileMappingW(HANDLE file, SECURITY_ATTRIBUTES*, DWORD protect, DWORD, DWORD, const wchar_t*);
void* MapViewOfFile(HANDLE mapping, DWORD access, DWORD, DWORD, SIZE_T);
BOOL UnmapViewOfFile(const void* view);
HANDLE CreateMutexW(SECURITY_ATTRIBUTES*, BOOL owner, const wchar_t* name);
BOOL ReleaseMutex(HANDLE mutex);
HANDLE CreateWaitableTimerExW(SECURITY_ATTRIBUTES*, const wchar_t*, DWORD flags, DWORD access);
BOOL SetWaitableTimerEx(HANDLE timer, const LARGE_INTEGER* due, LONG, void*, void*, void*, ULONG);
DWORD WaitForSingleObject(HANDLE handle, DWORD ms);  // timers and mutexes
BOOL CloseHandle(HANDLE handle);

DWORD GetFileAttributesA(const char* path);
DWORD GetFileAttributesW(const wchar_t* path);
BOOL MoveFileExA(const char* from, const char* to, DWORD flags);
// std::filesystem::path::c_str() is a wide string on Windows and a narrow one here.
inline BOOL MoveFileExW(const char* from, const char* to, DWORD flags) { return MoveFileExA(from, to, flags); }
BOOL DeleteFileW(const char* path);

// --- Memory ------------------------------------------------------------------
inline constexpr DWORD MEM_COMMIT = 0x1000, MEM_RESERVE = 0x2000, MEM_FREE = 0x10000;
inline constexpr DWORD PAGE_NOACCESS = 0x01, PAGE_READONLY = 0x02, PAGE_READWRITE = 0x04,
                       PAGE_EXECUTE_READ = 0x20, PAGE_EXECUTE_READWRITE = 0x40, PAGE_GUARD = 0x100;
struct MEMORY_BASIC_INFORMATION {
  void* BaseAddress;
  void* AllocationBase;
  DWORD AllocationProtect;
  SIZE_T RegionSize;
  DWORD State, Protect, Type;
};
// Whether the memory can be read now. The region ends after at most 64 KiB; Protect does not
// tell writable memory from read-only memory.
SIZE_T VirtualQuery(const void* address, MEMORY_BASIC_INFORMATION* out, SIZE_T size);
BOOL VirtualProtect(void* address, SIZE_T size, DWORD protect, DWORD* old);
BOOL ReadProcessMemory(HANDLE process, const void* from, void* to, SIZE_T size, SIZE_T* read);

// --- Modules and resources ---------------------------------------------------
HMODULE GetModuleHandleA(const char* name);  // null (the game) or rexruntime
HMODULE GetModuleHandleW(const wchar_t* name);
void* GetProcAddress(HMODULE module, const char* name);
DWORD GetModuleFileNameW(HMODULE module, wchar_t* path, DWORD size);  // the game's executable
// The files tools/build/linux/configure.cmake embeds from the .rc.in lists.
HRSRC FindResourceW(HMODULE, LPCWSTR name, LPCWSTR type);
inline HGLOBAL LoadResource(HMODULE, HRSRC resource) { return resource; }
void* LockResource(HGLOBAL resource);
DWORD SizeofResource(HMODULE, HRSRC resource);

// --- Text --------------------------------------------------------------------
inline constexpr UINT CP_UTF8 = 65001;
inline constexpr DWORD MB_ERR_INVALID_CHARS = 8;
int MultiByteToWideChar(UINT page, DWORD flags, const char* from, int size, wchar_t* to, int room);

// --- Keyboard and window -----------------------------------------------------
inline constexpr int VK_LBUTTON = 0x01, VK_RBUTTON = 0x02, VK_MBUTTON = 0x04, VK_XBUTTON1 = 0x05,
                     VK_XBUTTON2 = 0x06, VK_BACK = 0x08, VK_TAB = 0x09, VK_RETURN = 0x0D,
                     VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12, VK_PAUSE = 0x13,
                     VK_CAPITAL = 0x14, VK_ESCAPE = 0x1B, VK_SPACE = 0x20, VK_PRIOR = 0x21,
                     VK_NEXT = 0x22, VK_END = 0x23, VK_HOME = 0x24, VK_LEFT = 0x25, VK_UP = 0x26,
                     VK_RIGHT = 0x27, VK_DOWN = 0x28, VK_INSERT = 0x2D, VK_DELETE = 0x2E,
                     VK_F1 = 0x70, VK_F2 = 0x71, VK_F3 = 0x72, VK_F4 = 0x73, VK_F5 = 0x74,
                     VK_F6 = 0x75, VK_F7 = 0x76, VK_F8 = 0x77, VK_F9 = 0x78, VK_F10 = 0x79,
                     VK_F11 = 0x7A, VK_F12 = 0x7B, VK_LSHIFT = 0xA0, VK_RSHIFT = 0xA1,
                     VK_LCONTROL = 0xA2, VK_RCONTROL = 0xA3, VK_LMENU = 0xA4, VK_RMENU = 0xA5;
SHORT GetAsyncKeyState(int key);  // bit 15 only: down now
HWND GetForegroundWindow();       // the X11 window with the focus
DWORD GetWindowThreadProcessId(HWND window, DWORD* pid);

inline constexpr DWORD RIM_TYPEHID = 2;
inline constexpr UINT RIDI_DEVICEINFO = 0x2000000b;
struct RAWINPUTDEVICELIST {
  HANDLE hDevice;
  DWORD dwType;
};
struct RID_DEVICE_INFO_HID {
  DWORD dwVendorId, dwProductId, dwVersionNumber;
  USHORT usUsagePage, usUsage;
};
struct RID_DEVICE_INFO {
  DWORD cbSize, dwType;
  union {
    RID_DEVICE_INFO_HID hid;
  };
};
// Game controllers only.
UINT GetRawInputDeviceList(RAWINPUTDEVICELIST* list, UINT* count, UINT size);
UINT GetRawInputDeviceInfoW(HANDLE device, UINT command, void* data, UINT* size);

// --- COM (the picture decoder in wincodec.h) ---------------------------------
inline constexpr DWORD COINIT_MULTITHREADED = 0;
inline constexpr DWORD CLSCTX_INPROC_SERVER = 1;
inline HRESULT CoInitializeEx(void*, DWORD) { return S_OK; }
inline void CoUninitialize() {}
