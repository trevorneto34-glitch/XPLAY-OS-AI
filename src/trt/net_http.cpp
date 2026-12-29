// tiramisu/src/trt/net_http.cpp
// Minimal HTTP/1.1 client over real sockets. See net_http.h.
// Wine reference (structure only): dlls/wininet/netconnection.c,
// dlls/winhttp/net.c, dlls/wininet/utility.c, dlls/winhttp/url.c.
// Pinned Wine commit: d5fc2b8f6306fa5f82a9c4a1f1c77255e3defd3a.
#include "net_http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>
#include <string>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  pragma comment(lib, "ws2_32.lib")
#  if defined(TIRAMISU_UWP_HOST)
#    include <unknwn.h>
#    include <winrt/base.h>
#    include <winrt/windows.web.http.headers.h>
#    include <winrt/Windows.Foundation.h>
#    include <winrt/Windows.Foundation.Collections.h>
#    include <winrt/Windows.Storage.Streams.h>
#    include <winrt/Windows.Web.Http.h>
#    include <Windows.Web.Http.Filters.h>
#  else
#    include <winhttp.h>
#    pragma comment(lib, "winhttp.lib")
#  endif
typedef SOCKET sock_t;
#  define NET_CLOSE(s) closesocket(s)
#  define NET_INVALID INVALID_SOCKET
#else
#  include <arpa/inet.h>
#  include <errno.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <sys/types.h>
#  include <unistd.h>
typedef int sock_t;
#  define NET_CLOSE(s) close(s)
#  define NET_INVALID (-1)
#endif

namespace {

int g_last_err = 0;

void set_err(int e) { g_last_err = e; }

// One-time socket subsystem init (WSAStartup on Windows; no-op on POSIX).
int net_init_once(void) {
#ifdef _WIN32
  static int done = 0;
  if (!done) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    done = 1;
  }
#endif
  return 1;
}

// Wait until sock is readable (want_read=1) or writable (0), up to timeout_ms.
// Returns 1 ready, 0 timeout, -1 error.
int net_wait(sock_t s, int want_read, u32 timeout_ms) {
  fd_set set;
  FD_ZERO(&set);
  FD_SET(s, &set);
  struct timeval tv;
  tv.tv_sec = (long)(timeout_ms / 1000u);
  tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);
  int r;
#ifdef _WIN32
  r = select(0, want_read ? &set : nullptr, want_read ? nullptr : &set,
             nullptr, &tv);
#else
  r = select((int)s + 1, want_read ? &set : nullptr,
             want_read ? nullptr : &set, nullptr, &tv);
#endif
  if (r > 0) return 1;
  if (r == 0) return 0;
  return -1;
}

int net_send_all(sock_t s, const char* buf, u32 len, u32 timeout_ms) {
  u32 sent = 0;
  while (sent < len) {
    int w = net_wait(s, 0, timeout_ms);
    if (w <= 0) return 0;
#ifdef _WIN32
    int n = (int)send(s, buf + sent, (int)(len - sent), 0);
#else
    // MSG_NOSIGNAL: a peer that vanished mid-send must surface as an
    // error return, never kill the host process with SIGPIPE (Windows
    // has no such signal; bridge_ws2 does the same).
    int n = (int)send(s, buf + sent, (int)(len - sent), MSG_NOSIGNAL);
#endif
    if (n <= 0) return 0;
    sent += (u32)n;
  }
  return 1;
}

// --- URL helpers ---
int is_unreserved(char ch) {
  return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
         (ch >= '0' && ch <= '9') || ch == '-' || ch == '.' || ch == '_' ||
         ch == '~';
}

}  // namespace

extern "C" {

int trt_http_last_error(void) { return g_last_err; }

int trt_url_crack(const char* url, struct trt_url_parts* out) {
  if (!url || !out) return TRT_HTTP_E_INVALID_URL;
  memset(out, 0, sizeof(*out));
  // scheme
  const char* p = strstr(url, "://");
  if (!p) return TRT_HTTP_E_INVALID_URL;
  size_t slen = (size_t)(p - url);
  if (slen == 0 || slen >= sizeof(out->scheme)) return TRT_HTTP_E_INVALID_URL;
  for (size_t i = 0; i < slen; ++i) {
    char ch = url[i];
    if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
    out->scheme[i] = ch;
  }
  out->scheme[slen] = 0;
  if (strcmp(out->scheme, "http") == 0) {
    out->port = 80;
  } else if (strcmp(out->scheme, "https") == 0) {
    out->port = 443;
    out->is_https = 1;
  } else if (strcmp(out->scheme, "ftp") == 0) {
    out->port = 21;
  } else {
    return TRT_HTTP_E_INVALID_URL;
  }
  p += 3;
  // [user[:pass]@]host[:port][/path]
  const char* auth_end = p;
  while (*auth_end && *auth_end != '/') ++auth_end;
  const char* at = nullptr;
  for (const char* q = p; q < auth_end; ++q)
    if (*q == '@') at = q;
  const char* host_beg = p;
  if (at) {
    // user[:pass]@
    const char* colon = nullptr;
    for (const char* q = p; q < at; ++q)
      if (*q == ':') colon = q;
    size_t ulen = (size_t)((colon ? colon : at) - p);
    if (ulen >= sizeof(out->user)) ulen = sizeof(out->user) - 1;
    memcpy(out->user, p, ulen);
    out->user[ulen] = 0;
    if (colon) {
      size_t plen = (size_t)(at - colon - 1);
      if (plen >= sizeof(out->pass)) plen = sizeof(out->pass) - 1;
      memcpy(out->pass, colon + 1, plen);
      out->pass[plen] = 0;
    }
    host_beg = at + 1;
  }
  // host[:port] — IPv6 literals [::1]:port
  const char* host_end = host_beg;
  u16 port = out->port;
  if (*host_beg == '[') {
    const char* close = strchr(host_beg, ']');
    if (!close || close >= auth_end) return TRT_HTTP_E_INVALID_URL;
    host_end = close + 1;
    if (host_end < auth_end && *host_end == ':') {
      port = (u16)atoi(host_end + 1);
      if (port == 0) return TRT_HTTP_E_INVALID_URL;
    }
  } else {
    while (host_end < auth_end && *host_end != ':') ++host_end;
    if (host_end < auth_end && *host_end == ':') {
      port = (u16)atoi(host_end + 1);
      if (port == 0) return TRT_HTTP_E_INVALID_URL;
    }
  }
  out->port = port;
  size_t hlen = (size_t)(host_end - host_beg);
  if (hlen == 0 || hlen >= sizeof(out->host)) return TRT_HTTP_E_INVALID_URL;
  memcpy(out->host, host_beg, hlen);
  out->host[hlen] = 0;
  // lowercase host
  for (size_t i = 0; out->host[i]; ++i) {
    char ch = out->host[i];
    if (ch >= 'A' && ch <= 'Z') out->host[i] = (char)(ch - 'A' + 'a');
  }
  // path (default "/")
  if (*auth_end == '/') {
    size_t plen = strlen(auth_end);
    if (plen >= sizeof(out->path)) plen = sizeof(out->path) - 1;
    memcpy(out->path, auth_end, plen);
    out->path[plen] = 0;
  } else {
    out->path[0] = '/';
    out->path[1] = 0;
  }
  return TRT_HTTP_E_OK;
}

int trt_url_canonicalize(const char* url, char* out, u32 cap) {
  struct trt_url_parts parts;
  if (trt_url_crack(url, &parts) != TRT_HTTP_E_OK)
    return TRT_HTTP_E_INVALID_URL;
  // Resolve "." and ".." segments in the path.
  char segs[16][256];
  int nseg = 0;
  const char* p = parts.path;
  while (*p == '/') ++p;
  while (*p && nseg < 16) {
    const char* slash = strchr(p, '/');
    size_t len = slash ? (size_t)(slash - p) : strlen(p);
    if (len == 1 && p[0] == '.') {
      // skip
    } else if (len == 2 && p[0] == '.' && p[1] == '.') {
      if (nseg > 0) --nseg;
    } else if (len > 0) {
      if (len >= sizeof(segs[0])) len = sizeof(segs[0]) - 1;
      memcpy(segs[nseg], p, len);
      segs[nseg][len] = 0;
      ++nseg;
    }
    if (!slash) break;
    p = slash + 1;
  }
  // Build: scheme://host[:port]/seg/seg — omit the default port.
  char tmp[1408];
  int w = snprintf(tmp, sizeof(tmp), "%s://%s", parts.scheme, parts.host);
  u16 defport = parts.is_https ? (u16)443
                               : (strcmp(parts.scheme, "ftp") == 0 ? (u16)21
                                                                    : (u16)80);
  if (parts.port != defport)
    w += snprintf(tmp + w, sizeof(tmp) - (size_t)w, ":%u", parts.port);
  for (int i = 0; i < nseg; ++i)
    w += snprintf(tmp + w, sizeof(tmp) - (size_t)w, "/%s", segs[i]);
  if (nseg == 0) w += snprintf(tmp + w, sizeof(tmp) - (size_t)w, "/");
  // Percent-encode bytes that must not appear bare.
  u32 o = 0;
  for (int i = 0; tmp[i] && o + 1 < cap; ++i) {
    unsigned char ch = (unsigned char)tmp[i];
    if (is_unreserved((char)ch) || ch == ':' || ch == '/' || ch == '?' ||
        ch == '#' || ch == '&' || ch == '=' || ch == '+' || ch == '%' ||
        ch == '@' || ch == ';' || ch == ',' || ch == '$' || ch == '!' ||
        ch == '\'' || ch == '(' || ch == ')' || ch == '*' || ch == '~') {
      out[o++] = (char)ch;
    } else {
      if (o + 3 >= cap) break;
      snprintf(out + o, 4, "%%%02X", ch);
      o += 3;
    }
  }
  out[o] = 0;
  (void)w;
  return TRT_HTTP_E_OK;
}

int trt_url_create(const struct trt_url_parts* parts, char* out, u32 cap) {
  if (!parts || !out) return TRT_HTTP_E_INVALID_URL;
  char tmp[1408];
  int w = 0;
  if (parts->user[0]) {
    if (parts->pass[0])
      w = snprintf(tmp, sizeof(tmp), "%s://%s:%s@%s", parts->scheme,
                   parts->user, parts->pass, parts->host);
    else
      w = snprintf(tmp, sizeof(tmp), "%s://%s@%s", parts->scheme, parts->user,
                   parts->host);
  } else {
    w = snprintf(tmp, sizeof(tmp), "%s://%s", parts->scheme, parts->host);
  }
  u16 defport = parts->is_https ? (u16)443
                               : (strcmp(parts->scheme, "ftp") == 0 ? (u16)21
                                                                    : (u16)80);
  if (parts->port != defport)
    w += snprintf(tmp + w, sizeof(tmp) - (size_t)w, ":%u", parts->port);
  w += snprintf(tmp + w, sizeof(tmp) - (size_t)w, "%s", parts->path);
  (void)w;
  size_t len = strlen(tmp);
  if (len >= cap) return TRT_HTTP_E_INVALID_URL;
  memcpy(out, tmp, len + 1);
  return TRT_HTTP_E_OK;
}

namespace {

// Case-insensitive substring test (header values: "Chunked", "GZip", ...).
int contains_ci(const char* hay, const char* needle) {
  if (!hay || !needle || !*needle) return 0;
  size_t n = strlen(needle);
  for (const char* p = hay; *p; ++p) {
    size_t i = 0;
    while (i < n && p[i]) {
      char a = p[i], b = needle[i];
      if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
      if (a != b) break;
      ++i;
    }
    if (i == n) return 1;
  }
  return 0;
}

// Fill c->buf from the socket or the pull (TLS) source, respecting the
// timeout. Tri-state: 1 = data buffered, 0 = clean end of stream,
// -1 = failure (c->err set, named: timeout / truncated / TLS / connect).
// A clean EOF is never reported for a TLS failure, and vice versa.
int net_fill(struct trt_http_conn* c, u32 timeout_ms);

// Read one CRLF-terminated line from the buffered stream into line[].
// 1 = line read, 0 = clean EOF before a full line, -1 = failure.
int read_line(struct trt_http_conn* c, char* line, u32 cap,
              u32 timeout_ms) {
  u32 n = 0;
  while (n + 1 < cap) {
    if (c->buf_pos >= c->buf_len) {
      int f = net_fill(c, timeout_ms);
      if (f <= 0) {
        line[n] = 0;
        return f;  // 0 EOF, -1 error (err already named)
      }
    }
    char ch = c->buf[c->buf_pos++];
    if (ch == '\n') {
      if (n > 0 && line[n - 1] == '\r') --n;
      line[n] = 0;
      return 1;
    }
    line[n++] = ch;
  }
  // Over-long line: fail named instead of truncating (a truncated
  // Location/Content-Length would silently corrupt the download).
  c->err = TRT_HTTP_E_INVALID_RESPONSE;
  set_err(c->err);
  line[n] = 0;
  return -1;
}

}  // namespace

namespace {
int net_fill(struct trt_http_conn* c, u32 timeout_ms) {
  c->buf_pos = 0;
  c->buf_len = 0;
  if (c->pull_fill) {
    u32 got = 0;
    int perr = TRT_HTTP_E_OK;
    int r = c->pull_fill(c->pull_ctx, c->buf, (u32)sizeof(c->buf), &got,
                         &perr);
    if (r > 0 && got > 0) {
      if (got > sizeof(c->buf)) got = (u32)sizeof(c->buf);
      c->buf_len = got;
      return 1;
    }
    if (r == 0) return 0;  // clean end of the OS stream
    c->err = perr ? perr : (c->is_tls ? TRT_HTTP_E_TLS
                                      : TRT_HTTP_E_CANNOT_CONNECT);
    set_err(c->err);
    return -1;
  }
  if (c->sock == NET_INVALID) {
    c->err = TRT_HTTP_E_CANNOT_CONNECT;
    set_err(c->err);
    return -1;
  }
  int w = net_wait(c->sock, 1, timeout_ms);
  if (w <= 0) {
    c->err = (w == 0) ? TRT_HTTP_E_TIMEOUT : TRT_HTTP_E_CANNOT_CONNECT;
    set_err(c->err);
    return -1;
  }
  int n = (int)recv(c->sock, c->buf, (int)sizeof(c->buf), 0);
  if (n == 0) return 0;  // peer closed: clean EOF at the socket level
  if (n < 0) {
    c->err = TRT_HTTP_E_CANNOT_CONNECT;
    set_err(c->err);
    return -1;
  }
  c->buf_len = (u32)n;
  return 1;
}

// Chunked mode: make sure a chunk is open. 1 = chunk data follows,
// 0 = final chunk + trailers consumed (body complete), -1 = failure.
int chunk_prime(struct trt_http_conn* c, u32 timeout_ms) {
  if (c->chunk_done) return 0;
  if (c->chunk_remaining > 0) return 1;
  char line[128];
  int lr = read_line(c, line, sizeof(line), timeout_ms);
  if (lr != 1) {
    if (lr == 0) {  // EOF where a chunk size was owed: truncated body
      c->err = TRT_HTTP_E_TRUNCATED;
      set_err(c->err);
    }
    return -1;
  }
  // Chunk-size is hex, optionally followed by ";extensions". An empty or
  // non-hex size line is a protocol error, never a fake final chunk.
  const char* p = line;
  while (*p == ' ' || *p == '\t') ++p;
  int hex = (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') ||
            (*p >= 'A' && *p <= 'F');
  if (!hex) {
    c->err = TRT_HTTP_E_INVALID_RESPONSE;
    set_err(c->err);
    return -1;
  }
  unsigned long sz = strtoul(p, nullptr, 16);
  if (sz == 0) {
    for (;;) {  // trailers until the blank line
      lr = read_line(c, line, sizeof(line), timeout_ms);
      if (lr != 1) {
        if (lr == 0) {
          c->err = TRT_HTTP_E_TRUNCATED;
          set_err(c->err);
        }
        return -1;
      }
      if (line[0] == 0) break;
    }
    c->chunk_done = 1;
    c->eof = 1;
    return 0;
  }
  c->chunk_remaining = (u64)sz;
  return 1;
}

// Consume the CRLF after a chunk's data (bare LF tolerated, anything
// else is a protocol error). 1 = consumed, -1 = failure.
int chunk_consume_eol(struct trt_http_conn* c, u32 timeout_ms) {
  int saw_cr = 0;
  for (;;) {
    if (c->buf_pos >= c->buf_len) {
      int f = net_fill(c, timeout_ms);
      if (f <= 0) {
        if (f == 0) {
          c->err = TRT_HTTP_E_TRUNCATED;
          set_err(c->err);
        }
        return -1;
      }
    }
    char ch = c->buf[c->buf_pos];
    if (ch == '\r' && !saw_cr) {
      saw_cr = 1;
      ++c->buf_pos;
      continue;
    }
    if (ch == '\n') {
      ++c->buf_pos;
      return 1;
    }
    c->err = TRT_HTTP_E_INVALID_RESPONSE;
    set_err(c->err);
    return -1;
  }
}
}  // namespace


struct trt_http_conn* trt_http_open(const char* host, u16 port,
                                    const char* request, u32 req_len,
                                    u32 timeout_ms, int* err_out) {
  set_err(TRT_HTTP_E_OK);
  if (!net_init_once()) {
    if (err_out) *err_out = TRT_HTTP_E_CANNOT_CONNECT;
    return nullptr;
  }
  // Resolve host.
  char port_s[8];
  snprintf(port_s, sizeof(port_s), "%u", port);
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo* res = nullptr;
  int gai = getaddrinfo(host, port_s, &hints, &res);
  if (gai != 0 || !res) {
    set_err(TRT_HTTP_E_NAME_NOT_RESOLVED);
    if (err_out) *err_out = TRT_HTTP_E_NAME_NOT_RESOLVED;
    return nullptr;
  }
  // Try each address until one connects (bounded by timeout_ms total).
  sock_t s = NET_INVALID;
  for (struct addrinfo* ai = res; ai; ai = ai->ai_next) {
    s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (s == NET_INVALID) continue;
    // Non-blocking connect with timeout.
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
#else
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif
    int cr = connect(s, ai->ai_addr, (int)ai->ai_addrlen);
    int ok = 0;
    if (cr == 0) {
      ok = 1;
    } else {
#ifdef _WIN32
      if (WSAGetLastError() == WSAEWOULDBLOCK) {
        if (net_wait(s, 0, timeout_ms) == 1) {
          int so_err = 0;
          socklen_t sl = sizeof(so_err);
          getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&so_err, &sl);
          ok = (so_err == 0);
        }
      }
#else
      if (errno == EINPROGRESS) {
        if (net_wait(s, 0, timeout_ms) == 1) {
          int so_err = 0;
          socklen_t sl = sizeof(so_err);
          getsockopt(s, SOL_SOCKET, SO_ERROR, &so_err, &sl);
          ok = (so_err == 0);
        }
      }
#endif
    }
    if (ok) break;
    NET_CLOSE(s);
    s = NET_INVALID;
  }
  freeaddrinfo(res);
  if (s == NET_INVALID) {
    set_err(TRT_HTTP_E_CANNOT_CONNECT);
    if (err_out) *err_out = TRT_HTTP_E_CANNOT_CONNECT;
    return nullptr;
  }
  // Back to blocking mode.
#ifdef _WIN32
  {
    u_long nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
  }
#else
  {
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) fcntl(s, F_SETFL, fl & ~O_NONBLOCK);
  }
#endif
  // Send the request.
  if (!net_send_all(s, request, req_len, timeout_ms)) {
    NET_CLOSE(s);
    set_err(TRT_HTTP_E_CANNOT_CONNECT);
    if (err_out) *err_out = TRT_HTTP_E_CANNOT_CONNECT;
    return nullptr;
  }
  struct trt_http_conn* c =
      (struct trt_http_conn*)calloc(1, sizeof(struct trt_http_conn));
  if (!c) {
    NET_CLOSE(s);
    set_err(TRT_HTTP_E_NO_MEMORY);
    if (err_out) *err_out = TRT_HTTP_E_NO_MEMORY;
    return nullptr;
  }
  c->sock = (intptr_t)s;
  c->err = TRT_HTTP_E_OK;
  c->timeout_ms = timeout_ms ? timeout_ms : 30000;
  const int is_head =
      request && req_len >= 5 && memcmp(request, "HEAD ", 5) == 0;
  // Status line + headers. 1xx interim responses (100 Continue, 103
  // Early Hints from CDNs) carry their own header block and are skipped;
  // 101 is final (WebSocket upgrade). Header lines up to 8 KB so signed
  // CDN Location URLs survive; the whole block is capped at 1 MB.
  char line[8192];
  for (int interim = 0;; ++interim) {
    int lr = read_line(c, line, sizeof(line), timeout_ms);
    if (lr != 1) {
      int e = (lr < 0 && c->err) ? c->err : TRT_HTTP_E_CANNOT_CONNECT;
      trt_http_close(c);
      set_err(e);
      if (err_out) *err_out = e;
      return nullptr;
    }
    int status = 0;
    const char* sp = strchr(line, ' ');
    if (strncmp(line, "HTTP/", 5) == 0 && sp) status = atoi(sp + 1);
    if (status <= 0) {
      trt_http_close(c);
      set_err(TRT_HTTP_E_INVALID_RESPONSE);
      if (err_out) *err_out = TRT_HTTP_E_INVALID_RESPONSE;
      return nullptr;
    }
    c->status = status;
    u32 hcap = 4096;
    c->headers = (char*)malloc(hcap);
    if (!c->headers) {
      trt_http_close(c);
      set_err(TRT_HTTP_E_NO_MEMORY);
      if (err_out) *err_out = TRT_HTTP_E_NO_MEMORY;
      return nullptr;
    }
    c->headers[0] = 0;
    c->headers_len = 0;
    int bad = 0;
    for (;;) {
      lr = read_line(c, line, sizeof(line), timeout_ms);
      if (lr != 1) {
        bad = (lr < 0 && c->err) ? c->err : TRT_HTTP_E_CANNOT_CONNECT;
        break;
      }
      if (line[0] == 0) break;  // blank line = end of headers
      u32 llen = (u32)strlen(line);
      if (c->headers_len + llen + 3 > 1024u * 1024u) {
        bad = TRT_HTTP_E_NO_MEMORY;
        break;
      }
      if (c->headers_len + llen + 3 > hcap) {
        while (c->headers_len + llen + 3 > hcap) hcap *= 2;
        char* nb = (char*)realloc(c->headers, hcap);
        if (!nb) {
          bad = TRT_HTTP_E_NO_MEMORY;
          break;
        }
        c->headers = nb;
      }
      memcpy(c->headers + c->headers_len, line, llen);
      c->headers_len += llen;
      c->headers[c->headers_len++] = '\r';
      c->headers[c->headers_len++] = '\n';
      c->headers[c->headers_len] = 0;
    }
    if (bad) {
      trt_http_close(c);
      set_err(bad);
      if (err_out) *err_out = bad;
      return nullptr;
    }
    if (status >= 100 && status < 200 && status != 101) {
      if (interim >= 8) {
        trt_http_close(c);
        set_err(TRT_HTTP_E_INVALID_RESPONSE);
        if (err_out) *err_out = TRT_HTTP_E_INVALID_RESPONSE;
        return nullptr;
      }
      free(c->headers);
      c->headers = nullptr;
      c->headers_len = 0;
      continue;
    }
    break;
  }
  // Body mode. HEAD / 204 / 304 have no body whatever Content-Length
  // claims; chunked wins over Content-Length (RFC 9112) and the
  // Transfer-Encoding value match is case-insensitive.
  char te_buf[128] = {0}, cl_buf[64] = {0};
  int has_te = trt_http_header(c, "Transfer-Encoding", te_buf, sizeof(te_buf));
  int has_cl = trt_http_header(c, "Content-Length", cl_buf, sizeof(cl_buf));
  if (is_head || c->status == 204 || c->status == 304) {
    c->body_mode = 0;
    c->body_remaining = 0;
    c->body_total = 0;
    c->eof = 1;
  } else if (has_te && contains_ci(te_buf, "chunked")) {
    c->body_mode = 1;
    c->chunk_remaining = 0;
    c->chunk_done = 0;
    c->body_total = 0;  // unknown until the final chunk: honest progress
  } else if (has_cl) {
    c->body_mode = 0;
    c->body_remaining = (u64)strtoull(cl_buf, nullptr, 10);
    c->body_total = c->body_remaining;
    if (c->body_remaining == 0) c->eof = 1;
  } else {
    c->body_mode = 2;  // close-delimited
    c->body_total = 0;
  }
  if (err_out) *err_out = TRT_HTTP_E_OK;
  return c;
}

int trt_http_header(struct trt_http_conn* c, const char* name, char* out,
                    u32 cap) {
  if (!c || !c->headers || !name || !out || cap == 0) return 0;
  size_t nlen = strlen(name);
  char* p = c->headers;
  while (*p) {
    // case-insensitive match of "Name:"
    size_t i = 0;
    while (i < nlen && p[i] &&
           (p[i] == name[i] || (p[i] >= 'A' && p[i] <= 'Z' &&
                                p[i] - 'A' + 'a' == name[i]) ||
            (p[i] >= 'a' && p[i] <= 'z' && p[i] - 'a' + 'A' == name[i])))
      ++i;
    if (i == nlen && p[i] == ':') {
      char* v = p + (int)i + 1;
      while (*v == ' ' || *v == '\t') ++v;
      char* e = v;
      while (*e && *e != '\r' && *e != '\n') ++e;
      size_t vlen = (size_t)(e - v);
      if (vlen >= cap) vlen = cap - 1;
      memcpy(out, v, vlen);
      out[vlen] = 0;
      return 1;
    }
    // next line
    while (*p && *p != '\n') ++p;
    if (*p == '\n') ++p;
  }
  return 0;
}

u32 trt_http_available(struct trt_http_conn* c) {
  if (!c || c->eof) return 0;
  u64 buffered = (u64)(c->buf_len - c->buf_pos);
  if (c->body_mode == 0 && buffered > c->body_remaining)
    buffered = c->body_remaining;
  if (c->body_mode == 1 && buffered > c->chunk_remaining)
    buffered = c->chunk_remaining;  // framing bytes are not body bytes
  return buffered > 0xFFFFFFFFull ? 0xFFFFFFFFu : (u32)buffered;
}

int trt_http_wait_available(struct trt_http_conn* c, u32* avail) {
  if (!c || !avail) return 0;
  *avail = 0;
  if (c->pending_err) {
    c->err = c->pending_err;
    c->pending_err = 0;
    set_err(c->err);
    return 0;
  }
  if (c->eof) return 1;
  u32 a = trt_http_available(c);
  if (a > 0) {
    *avail = a;
    return 1;
  }
  const u32 timeout_ms = c->timeout_ms ? c->timeout_ms : 30000;
  if (c->body_mode == 1) {
    int pr = chunk_prime(c, timeout_ms);
    if (pr == 0) return 1;  // final chunk: clean EOF, avail stays 0
    if (pr < 0) return 0;
    if (c->buf_pos >= c->buf_len) {
      int f = net_fill(c, timeout_ms);
      if (f == 0) {
        c->err = TRT_HTTP_E_TRUNCATED;
        set_err(c->err);
        return 0;
      }
      if (f < 0) return 0;
    }
  } else {
    int f = net_fill(c, timeout_ms);
    if (f == 0) {
      if (c->body_mode == 0 && c->body_remaining > 0) {
        c->err = TRT_HTTP_E_TRUNCATED;
        set_err(c->err);
        return 0;
      }
      c->eof = 1;
      return 1;
    }
    if (f < 0) return 0;
  }
  *avail = trt_http_available(c);
  return 1;
}

void trt_http_progress(struct trt_http_conn* c, u64* done, u64* total) {
  if (done) *done = c ? c->body_read : 0;
  if (total) *total = c ? c->body_total : 0;
}

struct trt_http_conn* trt_http_conn_from_pull(
    int status, const char* headers, int no_body, int is_tls, void* ctx,
    trt_http_fill_fn fill, trt_http_close_fn close_fn, u32 timeout_ms,
    int* err_out) {
  if (!fill) {
    if (close_fn) close_fn(ctx);
    if (err_out) *err_out = TRT_HTTP_E_INVALID_RESPONSE;
    set_err(TRT_HTTP_E_INVALID_RESPONSE);
    return nullptr;
  }
  struct trt_http_conn* c =
      (struct trt_http_conn*)calloc(1, sizeof(struct trt_http_conn));
  if (!c) {
    if (close_fn) close_fn(ctx);
    if (err_out) *err_out = TRT_HTTP_E_NO_MEMORY;
    set_err(TRT_HTTP_E_NO_MEMORY);
    return nullptr;
  }
  c->sock = (intptr_t)NET_INVALID;
  c->status = status;
  c->is_tls = is_tls;
  c->pull_ctx = ctx;
  c->pull_fill = fill;
  c->pull_close = close_fn;
  c->timeout_ms = timeout_ms ? timeout_ms : 30000;
  const char* h = headers ? headers : "";
  size_t hlen = strlen(h);
  c->headers = (char*)malloc(hlen + 1);
  if (!c->headers) {
    trt_http_close(c);  // releases the pull source too
    if (err_out) *err_out = TRT_HTTP_E_NO_MEMORY;
    set_err(TRT_HTTP_E_NO_MEMORY);
    return nullptr;
  }
  memcpy(c->headers, h, hlen + 1);
  c->headers_len = (u32)hlen;
  // The OS stack already de-chunked. Content-Length bounds the body
  // unless the entity is content-encoded (the OS stack may have
  // decompressed it, so the wire length no longer matches the stream;
  // total is then honestly unknown and EOF ends the body).
  char cl_buf[64] = {0}, ce_buf[64] = {0};
  int has_cl = trt_http_header(c, "Content-Length", cl_buf, sizeof(cl_buf));
  int encoded = trt_http_header(c, "Content-Encoding", ce_buf,
                                sizeof(ce_buf)) &&
                !contains_ci(ce_buf, "identity");
  if (no_body || status == 204 || status == 304) {
    c->body_mode = 0;
    c->eof = 1;
  } else if (has_cl && !encoded) {
    c->body_mode = 0;
    c->body_remaining = (u64)strtoull(cl_buf, nullptr, 10);
    c->body_total = c->body_remaining;
    if (c->body_remaining == 0) c->eof = 1;
  } else {
    c->body_mode = 2;  // stream EOF ends the body
    c->body_total = 0;
  }
  if (err_out) *err_out = TRT_HTTP_E_OK;
  return c;
}

static int http_read_impl(struct trt_http_conn* c, char* buf, u32 len,
                          u32* got, int short_read) {
  if (!c || !buf || !got) return 0;
  *got = 0;
  if (len == 0) return 1;
  if (c->pending_err) {
    c->err = c->pending_err;
    c->pending_err = 0;
    set_err(c->err);
    return 0;
  }
  if (c->eof) return 1;
  const u32 timeout_ms = c->timeout_ms ? c->timeout_ms : 30000;
  u32 out = 0;
  // Deliver real bytes already copied before surfacing a failure: the
  // error is parked in pending_err and returned by the next read, so
  // progress never loses bytes and failure is never faked as EOF.
  int fail = 0;
  if (c->body_mode == 0) {
    u32 want = len;
    if ((u64)want > c->body_remaining) want = (u32)c->body_remaining;
    while (out < want) {
      if (c->buf_pos >= c->buf_len) {
        int f = net_fill(c, timeout_ms);
        if (f == 0) fail = TRT_HTTP_E_TRUNCATED;
        else if (f < 0) fail = c->err;
        if (fail) break;
      }
      u32 avail = c->buf_len - c->buf_pos;
      u32 take = want - out;
      if (take > avail) take = avail;
      memcpy(buf + out, c->buf + c->buf_pos, take);
      c->buf_pos += take;
      out += take;
      if (short_read) break;
    }
    c->body_remaining -= out;
    if (c->body_remaining == 0 && !fail) c->eof = 1;
  } else if (c->body_mode == 1) {
    while (out < len) {
      int pr = chunk_prime(c, timeout_ms);
      if (pr == 0) break;  // final chunk: eof set by chunk_prime
      if (pr < 0) {
        fail = c->err;
        break;
      }
      if (c->buf_pos >= c->buf_len) {
        int f = net_fill(c, timeout_ms);
        if (f == 0) fail = TRT_HTTP_E_TRUNCATED;
        else if (f < 0) fail = c->err;
        if (fail) break;
      }
      u32 avail = c->buf_len - c->buf_pos;
      u64 want64 = (u64)(len - out);
      if (want64 > c->chunk_remaining) want64 = c->chunk_remaining;
      u32 take = (u32)want64;
      if (take > avail) take = avail;
      memcpy(buf + out, c->buf + c->buf_pos, take);
      c->buf_pos += take;
      out += take;
      c->chunk_remaining -= take;
      if (c->chunk_remaining == 0 &&
          chunk_consume_eol(c, timeout_ms) < 0) {
        fail = c->err;
        break;
      }
      if (short_read && out > 0) break;
    }
  } else {
    // Close-delimited / pull stream: clean EOF ends the body; a named
    // failure (timeout, TLS) is an error, never EOF.
    while (out < len) {
      if (c->buf_pos >= c->buf_len) {
        int f = net_fill(c, timeout_ms);
        if (f == 0) {
          c->eof = 1;
          break;
        }
        if (f < 0) {
          fail = c->err;
          break;
        }
      }
      u32 avail = c->buf_len - c->buf_pos;
      u32 take = len - out;
      if (take > avail) take = avail;
      memcpy(buf + out, c->buf + c->buf_pos, take);
      c->buf_pos += take;
      out += take;
      if (short_read) break;
    }
  }
  c->body_read += out;
  *got = out;
  if (fail) {
    if (out > 0) {
      c->pending_err = fail;
      return 1;
    }
    c->err = fail;
    set_err(fail);
    return 0;
  }
  return 1;
}

int trt_http_read(struct trt_http_conn* c, char* buf, u32 len, u32* got) {
  return http_read_impl(c, buf, len, got, 0);
}
int trt_http_read_some(struct trt_http_conn* c, char* buf, u32 len,
                       u32* got) {
  return http_read_impl(c, buf, len, got, 1);
}

// Raw socket access (WebSocket upgrade path): buffered-then-live bytes with
// no HTTP body interpretation. Returns 1 on success (*got may be > 0),
// 0 on error/EOF/timeout with nothing to return.
int trt_http_read_raw(struct trt_http_conn* c, char* buf, u32 len, u32* got) {
  if (!c || !buf || !got) return 0;
  *got = 0;
  if (c->pull_fill) {  // wss upgrade: no raw stream behind OS TLS
    c->err = c->is_tls ? TRT_HTTP_E_TLS : TRT_HTTP_E_CANNOT_CONNECT;
    set_err(c->err);
    return 0;
  }
  if (c->sock == NET_INVALID) return 0;
  u32 timeout_ms = c->timeout_ms ? c->timeout_ms : 30000;
  u32 out = 0;
  // Buffered bytes first (read-ahead left over from the header read).
  if (c->buf_pos < c->buf_len) {
    u32 avail = c->buf_len - c->buf_pos;
    u32 take = len;
    if (take > avail) take = avail;
    memcpy(buf, c->buf + c->buf_pos, take);
    c->buf_pos += take;
    out += take;
  }
  // Then live bytes from the socket (one recv; the caller loops for more).
  if (out < len) {
    int w = net_wait(c->sock, 1, timeout_ms);
    if (w <= 0) {
      if (out > 0) {
        *got = out;
        return 1;
      }
      c->err = (w == 0) ? TRT_HTTP_E_TIMEOUT : TRT_HTTP_E_CANNOT_CONNECT;
      set_err(c->err);
      return 0;
    }
    int n = (int)recv(c->sock, buf + out, (int)(len - out), 0);
    if (n <= 0) {
      if (out > 0) {
        *got = out;
        return 1;
      }
      c->err = TRT_HTTP_E_CANNOT_CONNECT;
      set_err(c->err);
      return 0;
    }
    out += (u32)n;
  }
  *got = out;
  return 1;
}

int trt_http_send_raw(struct trt_http_conn* c, const char* buf, u32 len) {
  if (!c || !buf) return 0;
  if (c->pull_fill) {
    c->err = c->is_tls ? TRT_HTTP_E_TLS : TRT_HTTP_E_CANNOT_CONNECT;
    set_err(c->err);
    return 0;
  }
  if (c->sock == NET_INVALID) return 0;
  if (!net_send_all(c->sock, buf, len,
                    c->timeout_ms ? c->timeout_ms : 30000)) {
    c->err = TRT_HTTP_E_CANNOT_CONNECT;
    set_err(c->err);
    return 0;
  }
  return 1;
}

int trt_net_probe(const char* host, u16 port, u32 timeout_ms) {
  set_err(TRT_HTTP_E_OK);
  if (!host || !net_init_once()) return 0;
  char port_s[8];
  snprintf(port_s, sizeof(port_s), "%u", port);
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo* res = nullptr;
  int gai = getaddrinfo(host, port_s, &hints, &res);
  if (gai != 0 || !res) return 0;
  // Try each address until one connects (bounded by timeout_ms total).
  sock_t s = NET_INVALID;
  int ok = 0;
  for (struct addrinfo* ai = res; ai; ai = ai->ai_next) {
    s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (s == NET_INVALID) continue;
    // Non-blocking connect with timeout (same shape as trt_http_open).
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
#else
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif
    int cr = connect(s, ai->ai_addr, (int)ai->ai_addrlen);
    ok = 0;
    if (cr == 0) {
      ok = 1;
    } else {
#ifdef _WIN32
      if (WSAGetLastError() == WSAEWOULDBLOCK) {
        if (net_wait(s, 0, timeout_ms) == 1) {
          int so_err = 0;
          socklen_t sl = sizeof(so_err);
          getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&so_err, &sl);
          ok = (so_err == 0);
        }
      }
#else
      if (errno == EINPROGRESS) {
        if (net_wait(s, 0, timeout_ms) == 1) {
          int so_err = 0;
          socklen_t sl = sizeof(so_err);
          getsockopt(s, SOL_SOCKET, SO_ERROR, &so_err, &sl);
          ok = (so_err == 0);
        }
      }
#endif
    }
    if (ok) break;
    NET_CLOSE(s);
    s = NET_INVALID;
  }
  freeaddrinfo(res);
  if (s != NET_INVALID) NET_CLOSE(s);
  return ok;
}


}  // extern C (TLS impl is C++)

// ---- HTTPS via the OS TLS stack (streaming) ------------------------------
// Parse the caller's HTTP request text (request line, headers, blank
// line, body) and re-issue it through the OS stack so certificate
// validation, SNI and TLS are the platform's, never hand-rolled. The
// response body is NOT drained here: status/headers return as soon as
// they arrive and the OS stream stays open behind a pull source
// (trt_http_conn_from_pull), so patcher/CDN downloads stream with real
// progress and no size cap. Accept-Encoding is not forwarded: the OS
// stack may decompress, which would desync Content-Length accounting;
// identity encoding keeps progress truthful. A certificate/TLS failure
// is TRT_HTTP_E_TLS at open or mid-body, never a retry over HTTP.
namespace {
struct parsed_request {
  std::string verb;
  std::string target;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
};
bool parse_request_text(const char* req, u32 req_len, parsed_request* out) {
  const std::string text(req, req_len);
  const size_t line_end = text.find("\r\n");
  if (line_end == std::string::npos) return false;
  const std::string line = text.substr(0, line_end);
  const size_t sp1 = line.find(' ');
  const size_t sp2 = line.rfind(' ');
  if (!sp1 || sp1 == std::string::npos || sp2 <= sp1 ||
      (line.substr(sp2+1) != "HTTP/1.1" && line.substr(sp2+1) != "HTTP/1.0")) return false;
  for (unsigned char ch : line) if (ch < 32 || ch == 127) return false;
  out->verb = line.substr(0, sp1);
  out->target = line.substr(sp1 + 1, sp2 - sp1 - 1);
  if (out->target.empty() || out->target[0] != '/') return false;
  size_t pos = line_end + 2;
  bool complete = false;
  while (pos < text.size()) {
    const size_t e = text.find("\r\n", pos);
    if (e == std::string::npos) return false;
    if (e == pos) { pos = e + 2; complete = true; break; }
    const std::string h = text.substr(pos, e - pos);
    const size_t colon = h.find(':');
    if (!colon || colon == std::string::npos) return false;
    for (unsigned char ch : h) if ((ch < 32 && ch != '\t') || ch == 127) return false;
    {
      std::string v = h.substr(colon + 1);
      const size_t vs = v.find_first_not_of(" \t");
      out->headers.emplace_back(h.substr(0, colon),
                                vs == std::string::npos ? "" : v.substr(vs));
    }
    pos = e + 2;
  }
  if (!complete) return false;
  out->body = text.substr(pos);
  return true;
}
#ifdef _WIN32
bool header_is(const std::string& name, const char* want) {
  const size_t n = strlen(want);
  if (name.size() != n) return false;
  for (size_t i = 0; i < n; ++i) {
    char a = name[i], b = want[i];
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (a != b) return false;
  }
  return true;
}
// Headers the OS stack owns or that would desync streaming accounting.
bool header_skip(const std::string& name, bool skip_accept_encoding) {
  return header_is(name, "host") || header_is(name, "connection") ||
         header_is(name, "content-length") ||
         (skip_accept_encoding && header_is(name, "accept-encoding"));
}
#endif  // _WIN32
}  // namespace

#if defined(_WIN32) && defined(TIRAMISU_UWP_HOST)
// WinRT pull source: HttpClient + response + DataReader stay alive in
// the connection; each fill is one Partial LoadAsync, awaited with the
// guest's per-read timeout (not a whole-download deadline, so a large
// patch taking minutes streams instead of timing out).
struct winrt_pull {
  winrt::Windows::Foundation::IInspectable filter{nullptr};
  winrt::Windows::Web::Http::HttpClient client{nullptr};
  winrt::Windows::Web::Http::HttpResponseMessage response{nullptr};
  winrt::Windows::Storage::Streams::DataReader reader{nullptr};
  bool has_reader = false;
  u32 timeout_ms = 30000;
  template <typename Op>
  auto await_op(Op op) -> decltype(op.GetResults()) {
    if (op.wait_for(std::chrono::milliseconds(timeout_ms)) !=
        winrt::Windows::Foundation::AsyncStatus::Started)
      return op.GetResults();  // includes certificate errors
    op.Cancel();
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
  }
};
static int winrt_pull_fill(void* ctx_, char* buf, u32 cap, u32* got,
                           int* err) {
  winrt_pull* ctx = (winrt_pull*)ctx_;
  *got = 0;
  if (!ctx->has_reader) return 0;
  try {
    const u32 count = ctx->await_op(ctx->reader.LoadAsync(cap));
    if (count == 0) return 0;  // clean end of the TLS stream
    const u32 take = count > cap ? cap : count;
    ctx->reader.ReadBytes(winrt::array_view<uint8_t>(
        (uint8_t*)buf, (uint8_t*)buf + take));
    *got = take;
    return 1;
  } catch (const winrt::hresult_error& ex) {
    *err = ex.code() == HRESULT_FROM_WIN32(ERROR_TIMEOUT)
               ? TRT_HTTP_E_TIMEOUT
               : TRT_HTTP_E_TLS;  // named, never clean EOF
    return -1;
  } catch (...) {
    *err = TRT_HTTP_E_TLS;
    return -1;
  }
}
static void winrt_pull_close(void* ctx_) { delete (winrt_pull*)ctx_; }

static struct trt_http_conn* tls_open_os(const char* host, u16 port,
                                         const parsed_request& pr,
                                         u32 timeout_ms, int* err_out) {
  winrt_pull* pull = nullptr;
  try {
    try {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }
    using namespace winrt::Windows::Web::Http;
    pull = new winrt_pull();
    pull->timeout_ms = timeout_ms ? timeout_ms : 30000;
    const auto factory =
        winrt::get_activation_factory<winrt::Windows::Foundation::IActivationFactory>(
            RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter);
    pull->filter =
        factory.ActivateInstance<winrt::Windows::Foundation::IInspectable>();
    const auto options =
        pull->filter.as<::ABI::Windows::Web::Http::Filters::IHttpBaseProtocolFilter>();
    winrt::check_hresult(options->put_AllowAutoRedirect(false));
    winrt::check_hresult(options->put_AllowUI(false));
    pull->client = HttpClient(pull->filter.as<Filters::IHttpFilter>());
    const std::string url = "https://" + std::string(host) + ":" + std::to_string(port) + pr.target;
    HttpRequestMessage request(HttpMethod(winrt::to_hstring(pr.verb)),
                               winrt::Windows::Foundation::Uri(
                                   winrt::to_hstring(url)));
    if (!pr.body.empty()) {
      winrt::Windows::Storage::Streams::Buffer buf((uint32_t)pr.body.size());
      buf.Length((uint32_t)pr.body.size());
      auto writer = winrt::Windows::Storage::Streams::DataWriter();
      writer.WriteBytes(winrt::array_view<const uint8_t>(
          (const uint8_t*)pr.body.data(),
          (const uint8_t*)pr.body.data() + pr.body.size()));
      request.Content(HttpBufferContent(writer.DetachBuffer()));
    }
    for (const auto& h : pr.headers) {
      if (header_skip(h.first, true)) continue;  // WinRT may decompress
      if (header_is(h.first, "content-type") && request.Content()) {
        request.Content().Headers().TryAppendWithoutValidation(
            winrt::to_hstring(h.first), winrt::to_hstring(h.second));
      } else {
        request.Headers().TryAppendWithoutValidation(
            winrt::to_hstring(h.first), winrt::to_hstring(h.second));
      }
    }
    // Headers-read completion: return to the guest now, stream the body.
    pull->response = pull->await_op(pull->client.SendRequestAsync(
        request, HttpCompletionOption::ResponseHeadersRead));
    std::string headers;
    for (const auto& kv : pull->response.Headers()) {
      headers += winrt::to_string(kv.Key());
      headers += ": ";
      headers += winrt::to_string(kv.Value());
      headers += "\r\n";
    }
    if (pull->response.Content()) {
      for (const auto& kv : pull->response.Content().Headers()) {
        headers += winrt::to_string(kv.Key());
        headers += ": ";
        headers += winrt::to_string(kv.Value());
        headers += "\r\n";
      }
      using namespace winrt::Windows::Storage::Streams;
      pull->reader = DataReader(
          pull->await_op(pull->response.Content().ReadAsInputStreamAsync()));
      pull->reader.InputStreamOptions(InputStreamOptions::Partial);
      pull->has_reader = true;
    }
    struct trt_http_conn* c = trt_http_conn_from_pull(
        (int)pull->response.StatusCode(), headers.c_str(),
        pr.verb == "HEAD", 1, pull, winrt_pull_fill, winrt_pull_close,
        pull->timeout_ms, err_out);
    pull = nullptr;  // owned by the connection (or released on failure)
    return c;
  } catch (const winrt::hresult_error& ex) {
    delete pull;
    if (err_out)
      *err_out = ex.code() == HRESULT_FROM_WIN32(ERROR_TIMEOUT)
                     ? TRT_HTTP_E_TIMEOUT
                     : TRT_HTTP_E_TLS;
    return nullptr;
  } catch (...) {
    delete pull;
    if (err_out) *err_out = TRT_HTTP_E_TLS;
    set_err(TRT_HTTP_E_TLS);
    return nullptr;
  }
}
#elif defined(_WIN32)
// Desktop WinHTTP pull source: the HINTERNET request stays open and
// each fill is QueryDataAvailable + ReadData, exactly the streaming
// shape WinHttpReadData guests expect. No whole-body buffer, no cap.
struct winhttp_pull {
  HINTERNET ses = nullptr;
  HINTERNET con = nullptr;
  HINTERNET req = nullptr;
};
static int winhttp_map_err(DWORD e) {
  if (e == 12002) return TRT_HTTP_E_TIMEOUT;    // ERROR_WINHTTP_TIMEOUT
  if (e == 12030) return TRT_HTTP_E_TRUNCATED;  // CONNECTION_ERROR
  return TRT_HTTP_E_TLS;  // incl. 12157 SECURE_CHANNEL_ERROR
}
static int winhttp_pull_fill(void* ctx_, char* buf, u32 cap, u32* got,
                             int* err) {
  winhttp_pull* ctx = (winhttp_pull*)ctx_;
  *got = 0;
  DWORD avail = 0;
  if (!WinHttpQueryDataAvailable(ctx->req, &avail)) {
    *err = winhttp_map_err(GetLastError());
    return -1;
  }
  if (avail == 0) return 0;  // clean end of the TLS stream
  DWORD want = avail > cap ? cap : avail;
  DWORD read = 0;
  if (!WinHttpReadData(ctx->req, buf, want, &read)) {
    *err = winhttp_map_err(GetLastError());
    return -1;
  }
  if (read == 0) {
    *err = TRT_HTTP_E_TRUNCATED;  // promised bytes, then nothing
    return -1;
  }
  *got = (u32)read;
  return 1;
}
static void winhttp_pull_close(void* ctx_) {
  winhttp_pull* ctx = (winhttp_pull*)ctx_;
  if (ctx->req) WinHttpCloseHandle(ctx->req);
  if (ctx->con) WinHttpCloseHandle(ctx->con);
  if (ctx->ses) WinHttpCloseHandle(ctx->ses);
  delete ctx;
}
static struct trt_http_conn* tls_open_os(const char* host, u16 port,
                                         const parsed_request& pr,
                                         u32 timeout_ms, int* err_out) {
  std::wstring whost(host, host + strlen(host));
  std::wstring wverb(pr.verb.begin(), pr.verb.end());
  std::wstring wtarget(pr.target.begin(), pr.target.end());
  winhttp_pull* pull = new winhttp_pull();
  pull->ses = WinHttpOpen(L"Tiramisu/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!pull->ses) {
    delete pull;
    if (err_out) *err_out = TRT_HTTP_E_TLS;
    return nullptr;
  }
  WinHttpSetTimeouts(pull->ses, (int)timeout_ms, (int)timeout_ms,
                     (int)timeout_ms, (int)timeout_ms);
  pull->con = WinHttpConnect(pull->ses, whost.c_str(), port, 0);
  pull->req =
      pull->con ? WinHttpOpenRequest(pull->con, wverb.c_str(),
                                     wtarget.c_str(), nullptr,
                                     WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     WINHTTP_FLAG_SECURE)
                : nullptr;
  DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
  bool ok = pull->req &&
            WinHttpSetOption(pull->req, WINHTTP_OPTION_REDIRECT_POLICY,
                             &redirects, sizeof(redirects));
  std::string headers;
  int status = 0;
  if (ok) {
    std::wstring hdrs;
    for (const auto& h : pr.headers) {
      if (header_skip(h.first, false)) continue;  // no auto-decompress
      hdrs.append(h.first.begin(), h.first.end());
      hdrs += L": ";
      hdrs.append(h.second.begin(), h.second.end());
      hdrs += L"\r\n";
    }
    ok = WinHttpSendRequest(pull->req,
                            hdrs.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS
                                         : hdrs.c_str(),
                            (DWORD)-1L, (LPVOID)pr.body.data(),
                            (DWORD)pr.body.size(), (DWORD)pr.body.size(),
                            0) &&
         WinHttpReceiveResponse(pull->req, nullptr);
  }
  if (ok) {
    DWORD st = 0, slen = sizeof(st);
    ok = WinHttpQueryHeaders(pull->req,
                             WINHTTP_QUERY_STATUS_CODE |
                                 WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &st, &slen,
                             WINHTTP_NO_HEADER_INDEX);
    status = (int)st;
  }
  if (ok) {
    DWORD hlen = 0;
    WinHttpQueryHeaders(pull->req, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                        WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &hlen,
                        WINHTTP_NO_HEADER_INDEX);
    std::wstring wheader(hlen / sizeof(wchar_t) + 1, L'\0');
    ok = WinHttpQueryHeaders(pull->req, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                             WINHTTP_HEADER_NAME_BY_INDEX, wheader.data(),
                             &hlen, WINHTTP_NO_HEADER_INDEX);
    for (wchar_t ch : wheader)
      if (ch) headers.push_back(ch < 128 ? (char)ch : '?');
    const size_t eol = headers.find("\r\n");
    if (eol != std::string::npos) headers = headers.substr(eol + 2);
  }
  if (!ok) {
    int e = winhttp_map_err(GetLastError());
    winhttp_pull_close(pull);
    if (err_out) *err_out = e;
    set_err(e);
    return nullptr;
  }
  // Headers are in; the body streams through the pull source.
  return trt_http_conn_from_pull(status, headers.c_str(),
                                 pr.verb == "HEAD", 1, pull,
                                 winhttp_pull_fill, winhttp_pull_close,
                                 timeout_ms, err_out);
}
#else
static struct trt_http_conn* tls_open_os(const char*, u16,
                                         const parsed_request&, u32,
                                         int* err_out) {
  if (err_out) *err_out = TRT_HTTP_E_TLS;
  set_err(TRT_HTTP_E_TLS);
  return nullptr;
}
#endif

extern "C" {
struct trt_http_conn* trt_http_open_tls(const char* host, u16 port, int use_tls,
                                        const char* request, u32 req_len,
                                        u32 timeout_ms, int* err_out) {
  if (!use_tls)
    return trt_http_open(host, port, request, req_len, timeout_ms, err_out);
  int err = TRT_HTTP_E_INVALID_URL;
  trt_http_conn* result = nullptr;
  try {
    parsed_request pr;
    if (host && *host && !strpbrk(host, "/\\@?#\r\n\t ") && request &&
        parse_request_text(request, req_len, &pr)) {
      err = TRT_HTTP_E_OK;
      result = tls_open_os(host, port, pr, timeout_ms, &err);
    }
  } catch (const std::bad_alloc&) {
    err = TRT_HTTP_E_NO_MEMORY;
  }
  set_err(err);
  if (err_out) *err_out = err;
  return result;
}

void trt_http_close(struct trt_http_conn* c) {
  if (!c) return;
  if (c->pull_close) {
    c->pull_close(c->pull_ctx);  // closes the OS TLS stream/handles
    c->pull_ctx = nullptr;
    c->pull_fill = nullptr;
    c->pull_close = nullptr;
  }
  if (c->sock != NET_INVALID) {
    NET_CLOSE((sock_t)c->sock);
    c->sock = NET_INVALID;
  }
  free(c->headers);
  free(c);
}

}  // extern "C"
