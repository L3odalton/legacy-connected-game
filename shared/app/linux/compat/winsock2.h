// Winsock's calling conventions over BSD sockets, for the native Linux build (see windows.h).
#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <fmt/format.h>  // has names that the select macro below would break

#include <windows.h>

using SOCKET = int;
using u_long = unsigned long;
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR (-1)

struct WSADATA {
  WORD wVersion;
};
inline int WSAStartup(WORD version, WSADATA* data) {
  data->wVersion = version;
  return 0;
}
inline int WSACleanup() { return 0; }

// Winsock's numbers: the game gets them as XAM's socket errors.
inline constexpr int WSAEINTR = 10004, WSAEACCES = 10013, WSAEINVAL = 10022, WSAEWOULDBLOCK = 10035,
                     WSAEINPROGRESS = 10036, WSAEALREADY = 10037, WSAENOTSOCK = 10038,
                     WSAEMSGSIZE = 10040, WSAEADDRINUSE = 10048, WSAEADDRNOTAVAIL = 10049,
                     WSAENETUNREACH = 10051, WSAECONNABORTED = 10053, WSAECONNRESET = 10054,
                     WSAENOBUFS = 10055, WSAEISCONN = 10056, WSAENOTCONN = 10057,
                     WSAETIMEDOUT = 10060, WSAECONNREFUSED = 10061, WSAEHOSTUNREACH = 10065;
int WSAGetLastError();  // the calling thread's errno, or what WSASetLastError stored
void WSASetLastError(int error);

inline int closesocket(SOCKET s) { return ::close(s); }
inline int ioctlsocket(SOCKET s, long request, u_long* value) {
  int v = int(*value);
  const int result = ::ioctl(s, static_cast<unsigned long>(request), &v);
  *value = u_long(v);
  return result;
}

// Windows passes lengths as int and socket timeouts as a DWORD of milliseconds.
inline int setsockopt(SOCKET s, int level, int name, const char* value, int size) {
  if (level == SOL_SOCKET && (name == SO_RCVTIMEO || name == SO_SNDTIMEO) && size == sizeof(DWORD)) {
    DWORD ms;
    std::memcpy(&ms, value, sizeof(ms));
    const timeval t{time_t(ms / 1000), suseconds_t(ms % 1000 * 1000)};
    return ::setsockopt(s, level, name, static_cast<const void*>(&t), socklen_t(sizeof(t)));
  }
  return ::setsockopt(s, level, name, static_cast<const void*>(value), socklen_t(size));
}
inline int getsockopt(SOCKET s, int level, int name, char* value, int* size) {
  return ::getsockopt(s, level, name, static_cast<void*>(value), reinterpret_cast<socklen_t*>(size));
}
inline int getsockname(SOCKET s, sockaddr* name, int* size) {
  return ::getsockname(s, name, reinterpret_cast<socklen_t*>(size));
}
inline int recvfrom(SOCKET s, char* to, int size, int flags, sockaddr* from, int* from_size) {
  return int(::recvfrom(s, static_cast<void*>(to), size_t(size), flags, from,
                        reinterpret_cast<socklen_t*>(from_size)));
}
inline SOCKET accept(SOCKET s, sockaddr* from, int* from_size) {
  return ::accept(s, from, reinterpret_cast<socklen_t*>(from_size));
}

// Winsock ignores the first argument and leaves the timeout alone; FD_SET here is only good for
// descriptors below FD_SETSIZE.
inline int nhl_select(int, fd_set* read, fd_set* write, fd_set* except, const timeval* timeout) {
  timeval copy{};
  if (timeout) copy = *timeout;
  return (::select)(FD_SETSIZE, read, write, except, timeout ? &copy : nullptr);
}
#define select(n, r, w, e, t) nhl_select(n, r, w, e, t)
