// tiramisu/src/trt/net_http.h
// Minimal HTTP/1.1 client over real sockets, shared by the WinINet and
// WinHTTP bridges.
//
// Wine reference (structure only; the transport here is a compact blocking
// client, not a port of Wine's async state machines):
//   dlls/wininet/netconnection.c — connection + read/write + TLS hooks
//   dlls/winhttp/net.c           — socket + SSL session handling
//   dlls/wininet/utility.c       — URL crack / canonicalize logic
//   dlls/winhttp/url.c           — WinHttpCrackUrl / CreateUrl logic
// Pinned Wine commit: d5fc2b8f6306fa5f82a9c4a1f1c77255e3defd3a
// (wine-mirror/wine, Wine 12.0-rc1 era).
//
// HTTPS goes through the OS TLS stack: WinRT Windows.Web.Http on the
// UWP console host (Schannel-backed, certificate validation by the OS),
// WinHTTP on desktop Windows. The Linux test harness has no TLS stack
// and returns TRT_HTTP_E_TLS honestly. TLS bodies STREAM: the OS stream
// stays open behind a pull source and bytes are fetched on demand, so
// headers/status/progress are available before the body arrives and a
// multi-hundred-MB patcher download is never buffered whole (there is
// no body-size cap). A TLS failure is named TRT_HTTP_E_TLS and an https
// request is NEVER retried over plain HTTP.
//
// The transport uses the host socket API directly (#ifdef _WIN32 Winsock,
// else POSIX) — the same calls bridge_ws2.cpp's Windows half makes — so it
// works both on the console (UWP, internetClient + privateNetworkClientServer
// capabilities are declared in the manifest) and in the Linux test harness
// (loopback + real sockets).
#ifndef TIRAMISU_NET_HTTP_H
#define TIRAMISU_NET_HTTP_H

#include "trt.h"

#ifdef __cplusplus
extern "C" {
#endif

// WinINet-style error codes returned by the transport.
#define TRT_HTTP_E_OK 0
#define TRT_HTTP_E_CANNOT_CONNECT 12029  // ERROR_INTERNET_CANNOT_CONNECT
#define TRT_HTTP_E_TRUNCATED 12030       // ERROR_INTERNET_CONNECTION_ABORTED
#define TRT_HTTP_E_TIMEOUT 12002         // ERROR_INTERNET_TIMEOUT
#define TRT_HTTP_E_NAME_NOT_RESOLVED 12007  // ERROR_INTERNET_NAME_NOT_RESOLVED
#define TRT_HTTP_E_TLS 12057  // ERROR_INTERNET_SECURITY_CHANNEL_ERROR
#define TRT_HTTP_E_INVALID_URL 12005  // ERROR_INTERNET_UNRECOGNIZED_SCHEME
#define TRT_HTTP_E_INVALID_RESPONSE 12152  // ERROR_HTTP_INVALID_SERVER_RESPONSE
#define TRT_HTTP_E_NO_MEMORY 8        // ERROR_NOT_ENOUGH_MEMORY

// ---- URL parsing (shared by wininet + winhttp) ----
struct trt_url_parts {
  char scheme[16];   // "http" / "https" / "ftp" (lowercase)
  char host[256];
  u16 port;          // defaulted by scheme when absent
  char path[1024];   // always starts with '/' ("/" when absent)
  char user[128];
  char pass[128];
  int is_https;      // 1 when scheme is https
};

// Parse url into parts. Returns 0 on success, TRT_HTTP_E_INVALID_URL when
// the scheme is missing/unknown or the host is empty.
int trt_url_crack(const char* url, struct trt_url_parts* out);

// Normalise url (lowercase scheme+host, drop default port, resolve "." and
// ".." segments, percent-encode unsafe bytes). Returns 0 on success.
int trt_url_canonicalize(const char* url, char* out, u32 cap);

// Compose a URL from parts. Returns 0 on success.
int trt_url_create(const struct trt_url_parts* parts, char* out, u32 cap);

// ---- streaming pull source (OS TLS stream behind the body reader) ----
// fill: 1 = data (*got > 0 bytes written to buf), 0 = clean end of body,
// -1 = failure (*err gets a TRT_HTTP_E_* code; a TLS failure must report
// TRT_HTTP_E_TLS, never a clean EOF). close releases ctx exactly once.
typedef int (*trt_http_fill_fn)(void* ctx, char* buf, u32 cap, u32* got,
                                int* err);
typedef void (*trt_http_close_fn)(void* ctx);

// ---- HTTP connection (streaming body reader) ----
struct trt_http_conn {
  intptr_t sock;  // host socket (SOCKET on Windows, fd on Linux); -1 closed
  int status;  // HTTP status code from the status line (0 when not yet read)
  char* headers;     // raw header block (no status line), NUL-terminated
  u32 headers_len;
  // body reader state
  int body_mode;       // 0 = content-length, 1 = chunked, 2 = close/pull EOF
  u64 body_remaining;  // content-length mode: bytes left
  u64 chunk_remaining; // chunked mode: bytes left in current chunk
  int chunk_done;      // chunked mode: final chunk seen
  char buf[8192];      // read-ahead buffer
  u32 buf_len, buf_pos;
  int eof;             // 1 when the body is fully consumed
  int err;             // last transport error (TRT_HTTP_E_*)
  int pending_err;     // error to surface on the next read (bytes already
                       // delivered by the previous read stay delivered)
  u32 timeout_ms;      // per-fill receive timeout (guest session timeout)
  u64 body_total;      // Content-Length when known, else 0 (chunked/live)
  u64 body_read;       // body bytes delivered to callers so far
  int is_tls;          // body arrives over the OS TLS stack (pull source)
  // pull source (TLS): OS stream fetched on demand, never buffered whole.
  void* pull_ctx;
  trt_http_fill_fn pull_fill;
  trt_http_close_fn pull_close;
};

// Open a connection and send the full request text (request line + headers +
// blank line + optional body prefix). Reads the status line and headers
// (skipping 1xx interim responses except 101). Returns NULL on failure
// (err_out gets the TRT_HTTP_E_* code); on success the caller reads the
// body with trt_http_read().
struct trt_http_conn* trt_http_open(const char* host, u16 port,
                                    const char* request, u32 req_len,
                                    u32 timeout_ms, int* err_out);
// use_tls=1: request target must be origin-form; host/port are the TLS
// endpoint (SNI + certificate name). Proxy CONNECT is not supported.
// Returns as soon as response headers are read; the body streams.
struct trt_http_conn* trt_http_open_tls(const char* host, u16 port, int use_tls,
                                        const char* request, u32 req_len,
                                        u32 timeout_ms, int* err_out);

// Build a streaming connection over a pull source (the OS TLS paths use
// this; tests drive it with a fake source). headers is the raw header
// block (no status line); Content-Length / Content-Encoding / no-body
// status decide the body mode. Takes ownership of ctx on success AND on
// failure (pull_close is called either way exactly once... on success,
// at trt_http_close).
struct trt_http_conn* trt_http_conn_from_pull(
    int status, const char* headers, int no_body, int is_tls, void* ctx,
    trt_http_fill_fn fill, trt_http_close_fn close_fn, u32 timeout_ms,
    int* err_out);

// Read up to len body bytes. Returns 1 on success (*got may be 0 at EOF),
// 0 on transport error (use trt_http_last_error()). Bytes copied before a
// mid-body failure are delivered first; the failure surfaces on the next
// read, so progress accounting never loses real bytes.
int trt_http_read(struct trt_http_conn* c, char* buf, u32 len, u32* got);
// Short-read variant: returns as soon as some body bytes are available
// (at most one socket/stream fill), instead of filling the whole request.
// Async downloaders use this so progress/abort/suspend act at the
// granularity data actually arrives. Same return convention.
int trt_http_read_some(struct trt_http_conn* c, char* buf, u32 len, u32* got);

// How many body bytes are already buffered and available without a fill.
// Truthful: chunk framing is never counted, TLS bytes still in the OS
// stream are not claimed.
u32 trt_http_available(struct trt_http_conn* c);
// Like WinHttpQueryDataAvailable / InternetQueryDataAvailable: block
// (up to the connection timeout) until at least one body byte is
// buffered or the body ends. Returns 1 with *avail set (0 at clean
// EOF), 0 on error (timeout / truncated / TLS, named via last error).
int trt_http_wait_available(struct trt_http_conn* c, u32* avail);

// Streaming progress: bytes delivered so far and the known total
// (0 total = unknown: chunked or live content, reported honestly).
void trt_http_progress(struct trt_http_conn* c, u64* done, u64* total);

// Find a response header value by name (case-insensitive) and copy it into
// out (NUL-terminated). Returns 1 when found, 0 when absent. Does not modify
// the stored header block, so repeated lookups keep working.
int trt_http_header(struct trt_http_conn* c, const char* name, char* out,
                    u32 cap);

void trt_http_close(struct trt_http_conn* c);

// Last transport error for this thread (TRT_HTTP_E_*).
int trt_http_last_error(void);

// Raw socket access on an open connection (WebSocket upgrade path): read
// returns buffered-then-live bytes with no HTTP body interpretation; send
// writes bytes directly. Returns 1 on success, 0 on error/EOF. A TLS
// (pull) connection has no raw stream to hand over: named failure.
int trt_http_read_raw(struct trt_http_conn* c, char* buf, u32 len, u32* got);
int trt_http_send_raw(struct trt_http_conn* c, const char* buf, u32 len);

// Quick TCP reachability probe: 1 when host:port accepts a connection
// within timeout_ms, 0 otherwise. Used by InternetGetConnectedState and
// InternetCheckConnection (real probe, not a constant).
int trt_net_probe(const char* host, u16 port, u32 timeout_ms);

#ifdef __cplusplus
}
#endif

#endif  // TIRAMISU_NET_HTTP_H
