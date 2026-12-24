// The WinHTTP calls declared in shared/app/linux/compat/winhttp.h, over libcurl.

#include <winhttp.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <curl/curl.h>

namespace {

constexpr size_t kReplyLimit = 64u << 20;

std::string Narrow(const std::wstring& text) { return std::filesystem::path(text).string(); }

struct Timeouts {
  int connect = 60000, receive = 30000;  // WinHTTP's own
};

struct Session {
  std::string agent;
  Timeouts timeouts;
  std::mutex mutex;
  std::vector<CURL*> idle;  // each keeps its connections open for the next request
  ~Session() {
    for (CURL* c : idle) curl_easy_cleanup(c);
  }
};
struct Connection {
  std::shared_ptr<Session> session;
  std::string host;
  INTERNET_PORT port = 0;
};
struct Request {
  Connection connection;
  std::string method, path;
  bool secure = false, redirects = true;
  Timeouts timeouts;
  long status = 0;
  std::string location, body;
  size_t read = 0;
};

// What a HINTERNET points to; exactly one is set.
struct Object {
  std::shared_ptr<Session> session;
  std::unique_ptr<Connection> connection;
  std::unique_ptr<Request> request;
};
Object* Get(HINTERNET handle) { return static_cast<Object*>(handle); }
Request* GetRequest(HINTERNET handle) { return handle ? Get(handle)->request.get() : nullptr; }

size_t OnBody(char* data, size_t size, size_t count, void* to) {
  auto& body = static_cast<Request*>(to)->body;
  if (body.size() + size * count > kReplyLimit) return 0;
  body.append(data, size * count);
  return size * count;
}
size_t OnHeader(char* data, size_t size, size_t count, void* to) {
  auto* r = static_cast<Request*>(to);
  const std::string line(data, size * count);
  if (line.starts_with("HTTP/")) {  // the next reply of a redirect
    r->location.clear();
  } else if (strncasecmp(line.c_str(), "location:", 9) == 0) {
    const size_t from = line.find_first_not_of(" \t", 9), to_ = line.find_last_not_of(" \t\r\n");
    if (from != line.npos && to_ >= from) r->location = line.substr(from, to_ - from + 1);
  }
  return size * count;
}

}  // namespace

HINTERNET WinHttpOpen(const wchar_t* agent, DWORD, const wchar_t*, const wchar_t*, DWORD) {
  static const bool ready = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
  if (!ready) return nullptr;
  auto* object = new Object;
  object->session = std::make_shared<Session>();
  object->session->agent = Narrow(agent);
  return object;
}

HINTERNET WinHttpConnect(HINTERNET session, const wchar_t* host, INTERNET_PORT port, DWORD) {
  if (!session || !Get(session)->session) return nullptr;
  auto* object = new Object;
  object->connection = std::make_unique<Connection>(Get(session)->session, Narrow(host), port);
  return object;
}

HINTERNET WinHttpOpenRequest(HINTERNET connection, const wchar_t* method, const wchar_t* path, const wchar_t*,
                             const wchar_t*, const wchar_t**, DWORD flags) {
  if (!connection || !Get(connection)->connection) return nullptr;
  auto* object = new Object;
  object->request = std::make_unique<Request>();
  Request& r = *object->request;
  r.connection = *Get(connection)->connection;
  r.method = Narrow(method);
  r.path = Narrow(path);
  r.secure = flags & WINHTTP_FLAG_SECURE;
  r.timeouts = r.connection.session->timeouts;
  return object;
}

BOOL WinHttpSetTimeouts(HINTERNET handle, int, int connect, int, int receive) {
  if (!handle) return FALSE;
  const Timeouts t{connect, receive};
  if (Request* r = GetRequest(handle)) r->timeouts = t;
  else if (Get(handle)->session) Get(handle)->session->timeouts = t;
  else return FALSE;
  return TRUE;
}

BOOL WinHttpSetOption(HINTERNET handle, DWORD option, void* value, DWORD) {
  Request* r = GetRequest(handle);
  if (!r || option != WINHTTP_OPTION_REDIRECT_POLICY) return FALSE;
  r->redirects = *static_cast<DWORD*>(value) != WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
  return TRUE;
}

BOOL WinHttpSendRequest(HINTERNET request, const wchar_t* headers, DWORD, void* body, DWORD body_size, DWORD,
                        uintptr_t) {
  Request* r = GetRequest(request);
  if (!r) return FALSE;
  Session& session = *r->connection.session;
  CURL* curl = nullptr;
  {
    std::lock_guard lock(session.mutex);
    if (!session.idle.empty()) {
      curl = session.idle.back();
      session.idle.pop_back();
    }
  }
  if (curl) curl_easy_reset(curl);
  else if (!(curl = curl_easy_init())) return FALSE;

  const std::string& host = r->connection.host;
  const std::string url = (r->secure ? "https://" : "http://") +
                          (host.find(':') != host.npos && !host.starts_with('[') ? "[" + host + "]" : host) + ":" +
                          std::to_string(r->connection.port) + (r->path.starts_with('/') ? "" : "/") + r->path;
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_USERAGENT, session.agent.c_str());
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, r->redirects ? 1L : 0L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, r->secure ? "https" : "http,https");
  // WinHTTP's timeouts are per step: a connection to make, and silence while waiting for data.
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, long(r->timeouts.connect));
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, long(std::max(1, (r->timeouts.receive + 999) / 1000)));
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, OnBody);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, r);
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, OnHeader);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, r);
  if (body_size || r->method == "POST") {
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, long(body_size));
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_size ? static_cast<const char*>(body) : "");
  }
  if (r->method != "GET" || body_size) curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, r->method.c_str());
  curl_slist* list = curl_slist_append(nullptr, "Expect:");  // no wait for "100 Continue"
  const std::string lines = headers ? Narrow(headers) : "";
  for (size_t at = 0; at < lines.size();) {
    const size_t end = std::min(lines.find("\r\n", at), lines.size());
    if (end > at) list = curl_slist_append(list, lines.substr(at, end - at).c_str());
    at = end + 2;
  }
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);

  r->status = 0;
  r->read = 0;
  r->body.clear();
  r->location.clear();
  const CURLcode result = curl_easy_perform(curl);
  if (result == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &r->status);
  else SetLastError(12000 + DWORD(result));
  curl_slist_free_all(list);
  std::lock_guard lock(session.mutex);
  session.idle.push_back(curl);
  return result == CURLE_OK;
}

BOOL WinHttpReceiveResponse(HINTERNET request, void*) {
  const Request* r = GetRequest(request);
  return r && r->status;
}

BOOL WinHttpQueryHeaders(HINTERNET request, DWORD what, const wchar_t*, void* out, DWORD* size, DWORD*) {
  const Request* r = GetRequest(request);
  if (!r) return FALSE;
  if (what == (WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER) && *size >= sizeof(DWORD)) {
    *static_cast<DWORD*>(out) = DWORD(r->status);
    *size = sizeof(DWORD);
    return TRUE;
  }
  if (what == WINHTTP_QUERY_LOCATION && !r->location.empty()) {
    const std::wstring text = std::filesystem::path(r->location).wstring();
    const size_t bytes = text.size() * sizeof(wchar_t);
    if (bytes + sizeof(wchar_t) > *size) return FALSE;
    std::memcpy(out, text.c_str(), bytes + sizeof(wchar_t));
    *size = DWORD(bytes);
    return TRUE;
  }
  return FALSE;
}

BOOL WinHttpReadData(HINTERNET request, void* to, DWORD size, DWORD* read) {
  Request* r = GetRequest(request);
  if (!r) return FALSE;
  *read = DWORD(std::min<size_t>(size, r->body.size() - r->read));
  std::memcpy(to, r->body.data() + r->read, *read);
  r->read += *read;
  return TRUE;
}

BOOL WinHttpCloseHandle(HINTERNET handle) {
  delete Get(handle);
  return TRUE;
}

BOOL WinHttpCrackUrl(const wchar_t* url, DWORD, DWORD, URL_COMPONENTS* out) {
  const std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> parsed(curl_url(), curl_url_cleanup);
  if (!parsed || curl_url_set(parsed.get(), CURLUPART_URL, Narrow(url).c_str(), 0) != CURLUE_OK) return FALSE;
  auto part = [&](CURLUPart which, unsigned flags = 0) {
    char* text = nullptr;
    std::string value;
    if (curl_url_get(parsed.get(), which, &text, flags) == CURLUE_OK && text) value = text;
    curl_free(text);
    return value;
  };
  const std::string scheme = part(CURLUPART_SCHEME);
  if (scheme != "http" && scheme != "https") return FALSE;
  // Host and path into the caller's buffers; the path keeps its query, as without lpszExtraInfo.
  auto copy = [](const std::string& text, wchar_t* to, DWORD& length) {
    const std::wstring wide = std::filesystem::path(text).wstring();
    if (!to || wide.size() > length) return false;
    wmemcpy(to, wide.c_str(), wide.size() + 1);
    length = DWORD(wide.size());
    return true;
  };
  const std::string query = part(CURLUPART_QUERY);
  if (!copy(part(CURLUPART_HOST), out->lpszHostName, out->dwHostNameLength) ||
      !copy(part(CURLUPART_PATH) + (query.empty() ? "" : "?" + query), out->lpszUrlPath, out->dwUrlPathLength))
    return FALSE;
  out->nPort = INTERNET_PORT(std::strtoul(part(CURLUPART_PORT, CURLU_DEFAULT_PORT).c_str(), nullptr, 10));
  out->nScheme = scheme == "https" ? INTERNET_SCHEME_HTTPS : INTERNET_SCHEME_HTTP;
  return TRUE;
}
