// tiramisu/tests/test_https_streaming.cpp
// HTTPS-streaming lane: progressive download semantics over the shared
// transport (net_http) and the WinHTTP / WinINet / URLMon bridges.
// Loopback mock server only; no external network. The OS TLS stream is
// exercised through its pull-source contract (trt_http_conn_from_pull)
// with a fake source: headers/progress first, body on demand, a mid-body
// TLS failure named 12057 and never reported as clean EOF. An https
// request to a plain-HTTP endpoint must fail without the server ever
// seeing a plaintext request (no downgrade).
#include "../src/trt/trt.h"
#include "../src/trt/net_http.h"
#include "../src/trt/bridge_winhttp.h"
#include "../src/trt/bridge_wininet.h"
#include "../src/trt/bridge_urlmon.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

extern "C" {
int trt_bridge_register_kernel32(void);
int trt_bridge_register_ole(void);
void trt_vfs_mount(const char* drive_prefix, const char* host_path);
}

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (cond) {                                                                \
      ++g_pass;                                                                \
    } else {                                                                   \
      ++g_fail;                                                                \
      printf("  FAIL: %s (line %d)\n", msg, __LINE__);                         \
    }                                                                          \
  } while (0)

template <typename Fn>
static Fn sym(const char* mod, const char* name) {
  void* p = trt_resolve_export(mod, name, 0);
  if (!p) printf("  MISSING SYMBOL: %s!%s\n", mod, name);
  return reinterpret_cast<Fn>(p);
}
static void a2w(const char* s, u16* out, size_t cap) {
  size_t i = 0;
  for (; s[i] && i + 1 < cap; ++i) out[i] = (u16)(u8)s[i];
  out[i] = 0;
}
static long now_ms() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// ---- loopback mock server (one request per connection) ----
static int g_listen_fd = -1;
static int g_port = 0;
static volatile int g_req_count = 0;
static char g_last_req[4096];

static void send_str(int c, const char* s) {
  send(c, s, strlen(s), MSG_NOSIGNAL);
}

static void* server_thread(void*) {
  for (;;) {
    int c = accept(g_listen_fd, nullptr, nullptr);
    if (c < 0) return nullptr;
    char req[4096];
    size_t used = 0;
    while (used + 1 < sizeof(req)) {
      ssize_t n = recv(c, req + used, sizeof(req) - 1 - used, 0);
      if (n <= 0) break;
      used += (size_t)n;
      req[used] = 0;
      if (strstr(req, "\r\n\r\n")) break;
    }
    if (used == 0) {
      close(c);
      continue;
    }
    req[used] = 0;
    snprintf(g_last_req, sizeof(g_last_req), "%s", req);
    ++g_req_count;
    if (strstr(req, "GET /cl-drip")) {
      send_str(c, "HTTP/1.1 200 OK\r\nContent-Length: 30\r\n"
                  "Connection: close\r\n\r\n0123456789");
      usleep(400000);
      send_str(c, "ABCDEFGHIJ0123456789");
    } else if (strstr(req, "GET /chunked")) {
      // Capitalised Transfer-Encoding, chunk extension, trailer.
      send_str(c, "HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n"
                  "Connection: close\r\n\r\n5;ext=1\r\nhello\r\n");
      usleep(50000);
      send_str(c, "6\r\n world\r\n0\r\nX-Trailer: done\r\n\r\n");
    } else if (strstr(req, "GET /range")) {
      if (strstr(req, "Range: bytes=5-9")) {
        send_str(c, "HTTP/1.1 206 Partial Content\r\n"
                    "Content-Range: bytes 5-9/30\r\nContent-Length: 5\r\n"
                    "Connection: close\r\n\r\n56789");
      } else {
        send_str(c, "HTTP/1.1 200 OK\r\nContent-Length: 30\r\n"
                    "Connection: close\r\n\r\n0123456789ABCDEFGHIJ0123456789");
      }
    } else if (strstr(req, "GET /interim")) {
      send_str(c, "HTTP/1.1 103 Early Hints\r\nLink: </style.css>; rel=preload\r\n"
                  "\r\nHTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
                  "Connection: close\r\n\r\nhello");
    } else if (strstr(req, "GET /nocontent")) {
      send_str(c, "HTTP/1.1 204 No Content\r\nContent-Length: 100\r\n"
                  "Connection: close\r\n\r\n");
    } else if (strstr(req, "HEAD /head-target")) {
      send_str(c, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n"
                  "Connection: close\r\n\r\n");
    } else if (strstr(req, "GET /truncated")) {
      send_str(c, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n"
                  "Connection: close\r\n\r\n0123456789");
    } else if (strstr(req, "GET /chunk-truncated")) {
      send_str(c, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
                  "Connection: close\r\n\r\n5\r\nhello\r\n");
    } else if (strstr(req, "GET /close")) {
      send_str(c, "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nclose-body");
    } else if (strstr(req, "GET /long-location")) {
      char resp[4096];
      int w = snprintf(resp, sizeof(resp),
                       "HTTP/1.1 302 Found\r\nLocation: /signed?sig=");
      memset(resp + w, 'a', 2000);
      w += 2000;
      w += snprintf(resp + w, sizeof(resp) - w,
                    "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
      send(c, resp, w, MSG_NOSIGNAL);
    } else {
      send_str(c, "HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\n"
                  "Connection: close\r\n\r\nnope");
    }
    close(c);
  }
}

static bool start_server() {
  g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (g_listen_fd < 0) return false;
  int one = 1;
  setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (bind(g_listen_fd, (sockaddr*)&addr, sizeof(addr)) != 0) return false;
  socklen_t alen = sizeof(addr);
  getsockname(g_listen_fd, (sockaddr*)&addr, &alen);
  g_port = ntohs(addr.sin_port);
  if (listen(g_listen_fd, 8) != 0) return false;
  pthread_t th;
  return pthread_create(&th, nullptr, server_thread, nullptr) == 0;
}

static trt_http_conn* open_path(const char* verb, const char* path,
                                const char* extra_headers = "") {
  char req[1024];
  int w = snprintf(req, sizeof(req),
                   "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\n%s"
                   "Connection: close\r\n\r\n",
                   verb, path, extra_headers);
  int err = 0;
  return trt_http_open("127.0.0.1", (u16)g_port, req, (u32)w, 5000, &err);
}

// Drain a connection with read_some; returns bytes, sets *err on failure.
static int drain(trt_http_conn* c, char* out, int cap, int* err) {
  int total = 0;
  *err = 0;
  for (;;) {
    u32 got = 0;
    if (!trt_http_read_some(c, out + total, (u32)(cap - total), &got)) {
      *err = trt_http_last_error();
      break;
    }
    if (got == 0) break;
    total += (int)got;
    if (total >= cap) break;
  }
  out[total] = 0;
  return total;
}

// ---- fake pull source (the OS TLS stream contract) ----
struct fake_pull {
  const char* chunks[4];
  int n = 0, idx = 0, fills = 0, closed = 0, fail_err = 0;
};
static int fake_fill(void* ctx_, char* buf, u32 cap, u32* got, int* err) {
  fake_pull* f = (fake_pull*)ctx_;
  ++f->fills;
  *got = 0;
  if (f->idx < f->n) {
    const char* s = f->chunks[f->idx++];
    size_t len = strlen(s);
    if (len > cap) len = cap;
    memcpy(buf, s, len);
    *got = (u32)len;
    return 1;
  }
  if (f->fail_err) {
    *err = f->fail_err;
    return -1;
  }
  return 0;
}
static void fake_close(void* ctx_) { ((fake_pull*)ctx_)->closed++; }

int main() {
  signal(SIGPIPE, SIG_IGN);
  trt_bridge_boot(nullptr);
  trt_bridge_register_kernel32();
  trt_bridge_register_ole();
  trt_bridge_register_winhttp();
  trt_bridge_register_wininet();
  trt_bridge_register_urlmon();
  char drive[128];
  snprintf(drive, sizeof(drive), "/tmp/https-streaming-test-%d", (int)getpid());
  char cmd[256];
  snprintf(cmd, sizeof(cmd), "mkdir -p %s", drive);
  if (system(cmd) != 0) printf("  (mkdir scratch failed)\n");
  trt_vfs_mount("c:", drive);
  CHECK(start_server(), "mock server starts");

  // 1. Progressive CL drip: read_some returns the first bytes promptly,
  //    progress is truthful, wait_available primes without overclaiming.
  {
    trt_http_conn* c = open_path("GET", "/cl-drip");
    CHECK(c && c->status == 200, "cl-drip opens, headers first");
    if (c) {
      u64 done = 1, total = 0;
      trt_http_progress(c, &done, &total);
      CHECK(done == 0 && total == 30, "progress 0/30 before body");
      char buf[64];
      u32 got = 0;
      long t0 = now_ms();
      int ok = trt_http_read_some(c, buf, sizeof(buf), &got);
      long dt = now_ms() - t0;
      CHECK(ok && got == 10 && memcmp(buf, "0123456789", 10) == 0,
            "read_some returns arrived bytes");
      CHECK(dt < 300, "read_some does not wait for the whole body");
      trt_http_progress(c, &done, &total);
      CHECK(done == 10 && total == 30, "progress 10/30 mid-stream");
      int err = 0;
      int rest = drain(c, buf, sizeof(buf) - 1, &err);
      CHECK(err == 0 && rest == 20, "drip remainder drains cleanly");
      trt_http_progress(c, &done, &total);
      CHECK(done == 30 && total == 30, "progress 30/30 at EOF");
      u32 avail = 99;
      CHECK(trt_http_wait_available(c, &avail) && avail == 0,
            "wait_available at EOF is TRUE/0");
      trt_http_close(c);
    }
  }

  // 2. Chunked: capitalised TE, extension, trailer; available never
  //    counts framing bytes.
  {
    trt_http_conn* c = open_path("GET", "/chunked");
    CHECK(c && c->status == 200, "chunked opens");
    if (c) {
      CHECK(trt_http_available(c) <= 5, "available excludes chunk framing");
      u32 avail = 0;
      CHECK(trt_http_wait_available(c, &avail) && avail >= 1 && avail <= 5,
            "wait_available primes first chunk truthfully");
      char buf[64];
      int err = 0;
      int n = drain(c, buf, sizeof(buf) - 1, &err);
      CHECK(err == 0 && n == 11 && strcmp(buf, "hello world") == 0,
            "chunked body exact (extension+trailer handled)");
      u64 done = 0, total = 1;
      trt_http_progress(c, &done, &total);
      CHECK(done == 11 && total == 0, "chunked total honestly unknown");
      trt_http_close(c);
    }
  }

  // 3. Interim 103 is skipped; final status/body are the real ones.
  {
    trt_http_conn* c = open_path("GET", "/interim");
    CHECK(c && c->status == 200, "103 interim skipped to 200");
    if (c) {
      char buf[64];
      int err = 0;
      int n = drain(c, buf, sizeof(buf) - 1, &err);
      CHECK(err == 0 && n == 5 && strcmp(buf, "hello") == 0,
            "interim body is the final response body");
      trt_http_close(c);
    }
  }

  // 4. No-body statuses / HEAD: immediate clean EOF despite CL claim.
  {
    trt_http_conn* c = open_path("GET", "/nocontent");
    CHECK(c && c->status == 204, "204 opens");
    if (c) {
      char buf[8];
      u32 got = 99;
      CHECK(trt_http_read_some(c, buf, sizeof(buf), &got) && got == 0,
            "204 reads EOF immediately");
      trt_http_close(c);
    }
    c = open_path("HEAD", "/head-target");
    CHECK(c && c->status == 200, "HEAD opens");
    if (c) {
      char buf[8];
      u32 got = 99;
      CHECK(trt_http_read_some(c, buf, sizeof(buf), &got) && got == 0,
            "HEAD reads EOF immediately");
      trt_http_close(c);
    }
  }

  // 5. Truncated bodies fail named (12030), bytes already delivered
  //    stay delivered, never fake EOF success.
  {
    trt_http_conn* c = open_path("GET", "/truncated");
    CHECK(c != nullptr, "truncated opens");
    if (c) {
      char buf[64];
      int err = 0;
      int n = drain(c, buf, sizeof(buf) - 1, &err);
      CHECK(n == 10 && err == TRT_HTTP_E_TRUNCATED,
            "CL truncation: 10 real bytes then 12030");
      trt_http_close(c);
    }
    c = open_path("GET", "/chunk-truncated");
    CHECK(c != nullptr, "chunk-truncated opens");
    if (c) {
      char buf[64];
      int err = 0;
      int n = drain(c, buf, sizeof(buf) - 1, &err);
      CHECK(n == 5 && err == TRT_HTTP_E_TRUNCATED,
            "chunked truncation: 5 real bytes then 12030");
      trt_http_close(c);
    }
  }

  // 6. Close-delimited + long signed-URL Location header preserved.
  {
    trt_http_conn* c = open_path("GET", "/close");
    CHECK(c != nullptr, "close-delimited opens");
    if (c) {
      char buf[64];
      int err = 0;
      int n = drain(c, buf, sizeof(buf) - 1, &err);
      CHECK(err == 0 && strcmp(buf, "close-body") == 0,
            "close-delimited body exact");
      trt_http_close(c);
    }
    c = open_path("GET", "/long-location");
    CHECK(c && c->status == 302, "long-location opens 302");
    if (c) {
      static char loc[4096];
      CHECK(trt_http_header(c, "Location", loc, sizeof(loc)) &&
                strlen(loc) > 2000,
            "2KB Location header not truncated");
      trt_http_close(c);
    }
  }

  // 7. Pull source (OS TLS contract): streaming, progress, truthful
  //    available, clean EOF, close exactly once.
  {
    fake_pull f;
    f.chunks[0] = "hello ";
    f.chunks[1] = "world";
    f.n = 2;
    int err = 0;
    trt_http_conn* c = trt_http_conn_from_pull(
        200, "Content-Length: 11\r\n", 0, 1, &f, fake_fill, fake_close,
        5000, &err);
    CHECK(c != nullptr, "pull conn created");
    if (c) {
      CHECK(trt_http_available(c) == 0,
            "pull available claims nothing before a fill");
      u32 avail = 0;
      CHECK(trt_http_wait_available(c, &avail) && avail == 6,
            "pull wait_available primes one stream chunk");
      char buf[64];
      int derr = 0;
      int n = drain(c, buf, sizeof(buf) - 1, &derr);
      CHECK(derr == 0 && n == 11 && strcmp(buf, "hello world") == 0,
            "pull body streams exact");
      u64 done = 0, total = 0;
      trt_http_progress(c, &done, &total);
      CHECK(done == 11 && total == 11, "pull progress 11/11");
      trt_http_close(c);
      CHECK(f.closed == 1, "pull close exactly once");
    }
  }

  // 8. Pull mid-body TLS failure: partial bytes delivered, then 12057
  //    named — never clean EOF, never downgrade.
  {
    fake_pull f;
    f.chunks[0] = "partial";
    f.n = 1;
    f.fail_err = TRT_HTTP_E_TLS;
    int err = 0;
    trt_http_conn* c = trt_http_conn_from_pull(
        200, "Content-Length: 100\r\n", 0, 1, &f, fake_fill, fake_close,
        5000, &err);
    CHECK(c != nullptr, "pull TLS-fail conn created");
    if (c) {
      char buf[128];
      u32 got = 0;
      int ok = trt_http_read(c, buf, sizeof(buf), &got);
      CHECK(ok && got == 7 && memcmp(buf, "partial", 7) == 0,
            "bytes before TLS failure delivered");
      ok = trt_http_read(c, buf, sizeof(buf), &got);
      CHECK(!ok && trt_http_last_error() == TRT_HTTP_E_TLS,
            "mid-body TLS failure named 12057, not EOF");
      trt_http_close(c);
      CHECK(f.closed == 1, "pull TLS-fail close exactly once");
    }
  }

  // 9. Pull encoded entity: wire CL ignored, total unknown, stream EOF
  //    ends the (decompressed) body. No-body pull never fills.
  {
    fake_pull f;
    f.chunks[0] = "hello world";
    f.n = 1;
    int err = 0;
    trt_http_conn* c = trt_http_conn_from_pull(
        200, "Content-Length: 5\r\nContent-Encoding: gzip\r\n", 0, 1, &f,
        fake_fill, fake_close, 5000, &err);
    CHECK(c != nullptr, "pull encoded conn created");
    if (c) {
      char buf[64];
      int derr = 0;
      int n = drain(c, buf, sizeof(buf) - 1, &derr);
      u64 done = 0, total = 1;
      trt_http_progress(c, &done, &total);
      CHECK(derr == 0 && n == 11 && done == 11 && total == 0,
            "encoded pull: CL not trusted, total unknown");
      trt_http_close(c);
    }
    fake_pull f2;
    f2.chunks[0] = "never";
    f2.n = 1;
    c = trt_http_conn_from_pull(200, "Content-Length: 5\r\n", 1, 1, &f2,
                                fake_fill, fake_close, 5000, &err);
    CHECK(c != nullptr, "pull no-body conn created");
    if (c) {
      char buf[8];
      u32 got = 99;
      CHECK(trt_http_read_some(c, buf, sizeof(buf), &got) && got == 0 &&
                f2.fills == 0,
            "no-body pull EOFs without filling");
      trt_http_close(c);
    }
  }

  // 10. WinHTTP range request end-to-end (patcher resume shape).
  {
    using OpenFn = void*(TRT_GUEST_ABI*)(const u16*, u32, const u16*,
                                         const u16*, u32);
    using ConnectFn = void*(TRT_GUEST_ABI*)(void*, const u16*, u16, u32);
    using OpenReqFn = void*(TRT_GUEST_ABI*)(void*, const u16*, const u16*,
                                            const u16*, const u16*,
                                            const u16**, u32);
    using AddHdrFn = int(TRT_GUEST_ABI*)(void*, const u16*, u32, u32);
    using SendFn = int(TRT_GUEST_ABI*)(void*, const u16*, u32, void*, u32,
                                       u32, uintptr_t);
    using RecvFn = int(TRT_GUEST_ABI*)(void*, void*);
    using ReadFn = int(TRT_GUEST_ABI*)(void*, void*, u32, u32*);
    using QueryAvailFn = int(TRT_GUEST_ABI*)(void*, u32*);
    using QueryHdrFn = int(TRT_GUEST_ABI*)(void*, u32, const u16*, void*,
                                           u32*, u32*);
    using CloseFn = int(TRT_GUEST_ABI*)(void*);
    auto wh_open = sym<OpenFn>("winhttp.dll", "WinHttpOpen");
    auto wh_connect = sym<ConnectFn>("winhttp.dll", "WinHttpConnect");
    auto wh_req = sym<OpenReqFn>("winhttp.dll", "WinHttpOpenRequest");
    auto wh_add = sym<AddHdrFn>("winhttp.dll", "WinHttpAddRequestHeaders");
    auto wh_send = sym<SendFn>("winhttp.dll", "WinHttpSendRequest");
    auto wh_recv = sym<RecvFn>("winhttp.dll", "WinHttpReceiveResponse");
    auto wh_read = sym<ReadFn>("winhttp.dll", "WinHttpReadData");
    auto wh_avail = sym<QueryAvailFn>("winhttp.dll",
                                      "WinHttpQueryDataAvailable");
    auto wh_query = sym<QueryHdrFn>("winhttp.dll", "WinHttpQueryHeaders");
    auto wh_close = sym<CloseFn>("winhttp.dll", "WinHttpCloseHandle");
    CHECK(wh_open && wh_connect && wh_req && wh_add && wh_send && wh_recv &&
              wh_read && wh_avail && wh_query && wh_close,
          "winhttp streaming exports resolve");
    if (wh_open && wh_connect && wh_req && wh_send && wh_read) {
      u16 agent[16], server[16], verb[8], obj[16], range_hdr[32];
      a2w("Patcher/1", agent, 16);
      a2w("127.0.0.1", server, 16);
      a2w("GET", verb, 8);
      a2w("/range", obj, 16);
      a2w("Range: bytes=5-9", range_hdr, 32);
      void* s = wh_open(agent, 1, nullptr, nullptr, 0);
      void* cn = s ? wh_connect(s, server, (u16)g_port, 0) : nullptr;
      void* r = cn ? wh_req(cn, verb, obj, nullptr, nullptr, nullptr, 0)
                   : nullptr;
      CHECK(r != nullptr, "winhttp range request created");
      if (r) {
        CHECK(wh_add(r, range_hdr, 0xFFFFFFFFu, 0),
              "winhttp Range header added");
        CHECK(wh_send(r, nullptr, 0, nullptr, 0, 0, 0) &&
                  wh_recv(r, nullptr),
              "winhttp range send/receive");
        u32 status = 0, qlen = 4;
        CHECK(wh_query(r, 19u | 0x20000000u, nullptr, &status, &qlen,
                       nullptr) &&
                  status == 206,
              "winhttp range status 206");
        u16 cr_name[16];
        a2w("Content-Range", cr_name, 16);
        u16 cr_val[64];
        qlen = sizeof(cr_val);
        CHECK(wh_query(r, 0, cr_name, cr_val, &qlen, nullptr) &&
                  cr_val[0] == 'b',
              "winhttp Content-Range queryable");
        u32 avail = 0;
        CHECK(wh_avail(r, &avail) && avail >= 1 && avail <= 5,
              "winhttp QueryDataAvailable truthful");
        char body[16] = {0};
        u32 got = 0;
        CHECK(wh_read(r, body, 5, &got) && got == 5 &&
                  memcmp(body, "56789", 5) == 0,
              "winhttp range body exact");
        avail = 99;
        CHECK(wh_avail(r, &avail) && avail == 0,
              "winhttp QueryDataAvailable EOF 0");
        got = 99;
        CHECK(wh_read(r, body, 5, &got) && got == 0,
              "winhttp ReadData EOF 0");
        wh_close(r);
      }
      if (cn) wh_close(cn);
      if (s) wh_close(s);

      // https to the plain endpoint: named failure, and the server must
      // never see a plaintext request (no downgrade).
      int before = g_req_count;
      void* s2 = wh_open(agent, 1, nullptr, nullptr, 0);
      void* c2 = s2 ? wh_connect(s2, server, (u16)g_port, 0) : nullptr;
      void* r2 = c2 ? wh_req(c2, verb, obj, nullptr, nullptr, nullptr,
                             0x00800000u /*WINHTTP_FLAG_SECURE*/)
                    : nullptr;
      CHECK(r2 && !wh_send(r2, nullptr, 0, nullptr, 0, 0, 0),
            "winhttp https without TLS stack fails honestly");
      usleep(100000);
      CHECK(g_req_count == before,
            "https never downgraded: no plaintext request sent");
      if (r2) wh_close(r2);
      if (c2) wh_close(c2);
      if (s2) wh_close(s2);
    }
  }

  // 11. WinINet chunked streaming + QueryDataAvailable.
  {
    using OpenA = void*(TRT_GUEST_ABI*)(const char*, u32, const char*,
                                        const char*, u32);
    using ConnectA = void*(TRT_GUEST_ABI*)(void*, const char*, u16,
                                           const char*, const char*, u32,
                                           u32, uintptr_t);
    using OpenReqA = void*(TRT_GUEST_ABI*)(void*, const char*, const char*,
                                           const char*, const char*,
                                           const char**, u32, uintptr_t);
    using SendA = int(TRT_GUEST_ABI*)(void*, const char*, u32, void*, u32);
    using ReadF = int(TRT_GUEST_ABI*)(void*, void*, u32, u32*);
    using QueryAvail = int(TRT_GUEST_ABI*)(void*, u32*, u32, uintptr_t);
    using CloseH = int(TRT_GUEST_ABI*)(void*);
    auto open_a = sym<OpenA>("wininet.dll", "InternetOpenA");
    auto connect_a = sym<ConnectA>("wininet.dll", "InternetConnectA");
    auto open_req = sym<OpenReqA>("wininet.dll", "HttpOpenRequestA");
    auto send_a = sym<SendA>("wininet.dll", "HttpSendRequestA");
    auto read_f = sym<ReadF>("wininet.dll", "InternetReadFile");
    auto query_avail = sym<QueryAvail>("wininet.dll",
                                       "InternetQueryDataAvailable");
    auto close_h = sym<CloseH>("wininet.dll", "InternetCloseHandle");
    CHECK(open_a && connect_a && open_req && send_a && read_f &&
              query_avail && close_h,
          "wininet streaming exports resolve");
    if (open_a && connect_a && open_req && send_a && read_f) {
      void* h = open_a("Patcher/1", 1, nullptr, nullptr, 0);
      void* cn = h ? connect_a(h, "127.0.0.1", (u16)g_port, nullptr,
                               nullptr, 3, 0, 0)
                   : nullptr;
      void* r = cn ? open_req(cn, "GET", "/chunked", nullptr, nullptr,
                              nullptr, 0, 0)
                   : nullptr;
      CHECK(r && send_a(r, nullptr, 0, nullptr, 0),
            "wininet chunked send");
      if (r) {
        u32 avail = 0;
        CHECK(query_avail(r, &avail, 0, 0) && avail >= 1 && avail <= 5,
              "wininet QueryDataAvailable truthful (no framing)");
        char body[64] = {0};
        u32 total = 0;
        for (;;) {
          u32 n = 0;
          if (!read_f(r, body + total, sizeof(body) - 1 - total, &n) ||
              n == 0)
            break;
          total += n;
        }
        CHECK(total == 11 && strcmp(body, "hello world") == 0,
              "wininet chunked body exact");
        avail = 99;
        CHECK(query_avail(r, &avail, 0, 0) && avail == 0,
              "wininet QueryDataAvailable EOF 0");
        close_h(r);
      }
      if (cn) close_h(cn);
      if (h) close_h(h);
    }
  }

  // 12. URLMon truncated download is a failure, not S_OK with fewer bytes.
  {
    using DlFileA = i32(TRT_GUEST_ABI*)(void*, const char*, const char*,
                                        u32, void*);
    auto dl = sym<DlFileA>("urlmon.dll", "URLDownloadToFileA");
    CHECK(dl != nullptr, "URLDownloadToFileA resolves");
    if (dl) {
      char url[128];
      snprintf(url, sizeof(url), "http://127.0.0.1:%d/truncated", g_port);
      i32 hr = dl(nullptr, url, "C:\\dl\\truncated.bin", 0, nullptr);
      CHECK(hr != 0, "urlmon truncated download fails honestly");
    }
  }

  printf("test_https_streaming: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
