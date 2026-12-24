// The part of WinHTTP the game uses, over libcurl, for the native Linux build (see windows.h).
// Synchronous. WinHttpSendRequest runs the whole request and keeps the reply (at most 64 MiB)
// in memory; the other calls read from it.
#pragma once

#include <windows.h>

using HINTERNET = void*;
using INTERNET_PORT = WORD;

#define WINHTTP_NO_PROXY_NAME nullptr
#define WINHTTP_NO_PROXY_BYPASS nullptr
#define WINHTTP_NO_REFERER nullptr
#define WINHTTP_DEFAULT_ACCEPT_TYPES nullptr
#define WINHTTP_NO_ADDITIONAL_HEADERS nullptr
#define WINHTTP_NO_REQUEST_DATA nullptr
#define WINHTTP_HEADER_NAME_BY_INDEX nullptr
#define WINHTTP_NO_HEADER_INDEX nullptr

inline constexpr DWORD WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY = 4, WINHTTP_FLAG_SECURE = 0x00800000,
                       WINHTTP_OPTION_REDIRECT_POLICY = 88, WINHTTP_OPTION_REDIRECT_POLICY_NEVER = 0,
                       WINHTTP_QUERY_STATUS_CODE = 19, WINHTTP_QUERY_LOCATION = 33,
                       WINHTTP_QUERY_FLAG_NUMBER = 0x20000000;
inline constexpr INTERNET_PORT INTERNET_DEFAULT_HTTP_PORT = 80, INTERNET_DEFAULT_HTTPS_PORT = 443;
inline constexpr int INTERNET_SCHEME_HTTP = 1, INTERNET_SCHEME_HTTPS = 2;

struct URL_COMPONENTS {
  DWORD dwStructSize;
  wchar_t* lpszScheme;
  DWORD dwSchemeLength;
  int nScheme;
  wchar_t* lpszHostName;
  DWORD dwHostNameLength;
  INTERNET_PORT nPort;
  wchar_t* lpszUserName;
  DWORD dwUserNameLength;
  wchar_t* lpszPassword;
  DWORD dwPasswordLength;
  wchar_t* lpszUrlPath;
  DWORD dwUrlPathLength;
  wchar_t* lpszExtraInfo;
  DWORD dwExtraInfoLength;
};

HINTERNET WinHttpOpen(const wchar_t* agent, DWORD access, const wchar_t* proxy, const wchar_t* bypass, DWORD flags);
HINTERNET WinHttpConnect(HINTERNET session, const wchar_t* host, INTERNET_PORT port, DWORD);
HINTERNET WinHttpOpenRequest(HINTERNET connection, const wchar_t* method, const wchar_t* path, const wchar_t* version,
                             const wchar_t* referer, const wchar_t** accept, DWORD flags);
BOOL WinHttpSetTimeouts(HINTERNET handle, int resolve, int connect, int send, int receive);
BOOL WinHttpSetOption(HINTERNET handle, DWORD option, void* value, DWORD size);
BOOL WinHttpSendRequest(HINTERNET request, const wchar_t* headers, DWORD headers_size, void* body, DWORD body_size,
                        DWORD total, uintptr_t context);
BOOL WinHttpReceiveResponse(HINTERNET request, void*);
// The status code as a number, or the Location header.
BOOL WinHttpQueryHeaders(HINTERNET request, DWORD what, const wchar_t* name, void* out, DWORD* size, DWORD* index);
BOOL WinHttpReadData(HINTERNET request, void* to, DWORD size, DWORD* read);
BOOL WinHttpCloseHandle(HINTERNET handle);
BOOL WinHttpCrackUrl(const wchar_t* url, DWORD size, DWORD flags, URL_COMPONENTS* out);
