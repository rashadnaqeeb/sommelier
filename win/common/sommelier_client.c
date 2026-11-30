// The Sommelier client core. See sommelier_client.h.
#include <winsock2.h>
#include "sommelier_client.h"

#define DEFAULT_PORT 47800
#define CONNECT_TIMEOUT_MS 250
#define SEND_TIMEOUT_MS 1000
#define VERSION_TIMEOUT_MS 2000   // a helper answers 'V' at once; an older one drops the connection instead
#define RENDER_TIMEOUT_MS 30000   // between frames of a render's answer (the helper gives up on a render after 5 s
                                  // without progress, but a long text renders in full before the first piece)
#define PROTOCOL_VERSION 2
#define CAP_RENDER 1
#define CAP_SPEECH_STATUS 2       // 'S' and 'X' on the render connection count toward 'Q', which says when they are done
#define STATUS_TIMEOUT_MS 2000    // a helper answers 'Q' at once
#define MAX_VOICE_BYTES 256
#define MAX_ANSWER_FRAME (64 * 1024)
#define SML_MARKER_FRESH_SECONDS 10
#define MAX_TOKEN 64
#define PATH_ROOM 1024

// Winsock, bound on first use.
typedef int(WSAAPI *WSAStartup_t)(WORD, LPWSADATA);
typedef int(WSAAPI *WSAGetLastError_t)(void);
typedef SOCKET(WSAAPI *socket_t)(int, int, int);
typedef int(WSAAPI *connect_t)(SOCKET, const struct sockaddr *, int);
typedef int(WSAAPI *send_t)(SOCKET, const char *, int, int);
typedef int(WSAAPI *recv_t)(SOCKET, char *, int, int);
typedef int(WSAAPI *closesocket_t)(SOCKET);
typedef int(WSAAPI *ioctlsocket_t)(SOCKET, long, u_long *);
typedef int(WSAAPI *select_t)(int, fd_set *, fd_set *, fd_set *, const struct timeval *);
typedef int(WSAAPI *getsockopt_t)(SOCKET, int, int, char *, int *);
typedef int(WSAAPI *setsockopt_t)(SOCKET, int, int, const char *, int);
typedef int(WSAAPI *WSAFDIsSet_t)(SOCKET, fd_set *);
typedef u_short(WSAAPI *htons_t)(u_short);

static struct {
  WSAStartup_t WSAStartup;
  WSAGetLastError_t WSAGetLastError;
  socket_t socket;
  connect_t connect;
  send_t send;
  recv_t recv;
  closesocket_t closesocket;
  ioctlsocket_t ioctlsocket;
  select_t select;
  getsockopt_t getsockopt;
  setsockopt_t setsockopt;
  WSAFDIsSet_t WSAFDIsSet;
  htons_t htons;
} ws;

// How `sommelier patch` tells its own DLLs from a game's: every Sommelier DLL carries this string.
__attribute__((used)) static const char g_marker[] = "SOMMELIER-DLL 1";

static CRITICAL_SECTION g_lock;          // the speaking connection, and loading Winsock
static SOCKET g_sock = INVALID_SOCKET;
static CRITICAL_SECTION g_render_lock;   // the render connection; taken before g_lock, never inside it
static SOCKET g_render_sock = INVALID_SOCKET;
static uint32_t g_render_caps;           // what the helper on g_render_sock said it can do
static uint32_t g_render_id;
static char g_no_render_token[MAX_TOKEN]; // the token of a helper that answered 'V' by hanging up: it cannot render
static uint32_t g_no_render_len;
static char *g_answer;                   // MAX_ANSWER_FRAME bytes for the frames of an answer, made on first use
static bool g_ws_ready;
static bool g_ws_failed;
static ULONGLONG g_said_until;           // when speech from sml_say is estimated to end, for a helper that cannot say

// No C runtime, so no memcpy or memset; volatile keeps the compiler from turning these back into them.
void sml_zero(void *dst, uint32_t n) {
  volatile char *d = (volatile char *)dst;
  while (n--) *d++ = 0;
}

void sml_copy(void *dst, const void *src, uint32_t n) {
  volatile char *d = (volatile char *)dst;
  const char *s = (const char *)src;
  while (n--) *d++ = *s++;
}

uint32_t sml_strlen(const char *s) {
  uint32_t n = 0;
  while (s[n] != 0 && n <= SML_MAX_TEXT_BYTES) ++n;  // past the limit the length no longer matters
  return n;
}

void sml_debug(const char *line) {
  static int enabled = -1;
  if (enabled < 0) enabled = GetEnvironmentVariableA("SOMMELIER_DEBUG", NULL, 0) > 0;
  if (enabled) OutputDebugStringA(line);
}

static unsigned short helper_port(void) {
  char buf[16];
  DWORD n = GetEnvironmentVariableA("SOMMELIER_PORT", buf, sizeof buf);
  if (n == 0 || n >= sizeof buf) return DEFAULT_PORT;
  long v = 0;
  for (DWORD i = 0; i < n; ++i) {
    if (buf[i] < '0' || buf[i] > '9') return DEFAULT_PORT;
    v = v * 10 + (buf[i] - '0');
    if (v > 65535) return DEFAULT_PORT;
  }
  return v > 0 ? (unsigned short)v : DEFAULT_PORT;
}

// <Mac home>\Library\Application Support\Sommelier\<leaf>. Wine gives every Windows program the Mac home as
// WINEHOMEDIR in NT form ("\??\Z:\Users\name", or "\??\unix\Users\name" in a bottle without a Z: drive);
// HOME is not passed through. "\??\" becomes the Win32 "\\?\" prefix, which both forms accept. On real
// Windows WINEHOMEDIR does not exist, so nothing here is ever found.
static DWORD sommelier_path(wchar_t *path, DWORD room, const wchar_t *leaf, DWORD leaf_len) {
  static const wchar_t dir[] = L"\\Library\\Application Support\\Sommelier\\";
  const DWORD dir_len = sizeof dir / sizeof dir[0] - 1;
  DWORD n = GetEnvironmentVariableW(L"WINEHOMEDIR", path, room);
  if (n == 0 || n + dir_len + leaf_len + 6 >= room) return 0;
  if (n > 4 && path[0] == L'\\' && path[1] == L'?' && path[2] == L'?' && path[3] == L'\\') path[1] = L'\\';
  sml_copy(path + n, dir, dir_len * sizeof(wchar_t));
  n += dir_len;
  sml_copy(path + n, leaf, leaf_len * sizeof(wchar_t));
  n += leaf_len;
  path[n] = 0;
  return n;
}

static bool marker_path(wchar_t *path, DWORD room) {
  static const wchar_t leaf[] = L"listening-";
  DWORD n = sommelier_path(path, room, leaf, sizeof leaf / sizeof leaf[0] - 1);
  if (n == 0) return false;
  wchar_t digits[6];
  int d = 0;
  for (unsigned v = helper_port(); v > 0 || d == 0; v /= 10) digits[d++] = (wchar_t)(L'0' + v % 10);
  while (d > 0) path[n++] = digits[--d];
  path[n] = 0;
  return true;
}

static uint64_t file_time_u64(FILETIME t) {
  return ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime;
}

// Whether a live helper is listening: its marker exists and was touched within SML_MARKER_FRESH_SECONDS.
static bool helper_listening(void) {
  wchar_t path[PATH_ROOM];
  if (!marker_path(path, PATH_ROOM)) return false;
  WIN32_FILE_ATTRIBUTE_DATA a;
  if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    return false;
  FILETIME now_ft;
  GetSystemTimeAsFileTime(&now_ft);
  uint64_t now = file_time_u64(now_ft), touched = file_time_u64(a.ftLastWriteTime);
  const uint64_t window = (uint64_t)SML_MARKER_FRESH_SECONDS * 10000000u;  // FILETIME counts 100 ns
  return touched + window >= now && touched <= now + window;
}

// The token from the marker ("<pid> <token>"); its length, or 0 when there is none.
static uint32_t read_token(char *token, uint32_t room) {
  wchar_t path[PATH_ROOM];
  if (!marker_path(path, PATH_ROOM)) return 0;
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (f == INVALID_HANDLE_VALUE) return 0;
  char buf[128];
  DWORD got = 0;
  BOOL ok = ReadFile(f, buf, sizeof buf - 1, &got, NULL);
  CloseHandle(f);
  if (!ok) return 0;
  DWORD i = 0;
  while (i < got && buf[i] != ' ') ++i;  // the pid
  while (i < got && buf[i] == ' ') ++i;
  uint32_t n = 0;
  while (i < got && n < room && buf[i] > ' ' && buf[i] < 0x7f) token[n++] = buf[i++];
  if (i < got && buf[i] > ' ') return 0;  // longer than room: not a token this build understands
  return n;
}

bool sml_installed(void) {
  static const wchar_t leaf[] = L"sommelier-run";
  wchar_t path[PATH_ROOM];
  if (sommelier_path(path, PATH_ROOM, leaf, sizeof leaf / sizeof leaf[0] - 1) == 0) return false;
  DWORD attr = GetFileAttributesW(path);
  return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) || helper_listening();
}

static bool load_winsock_locked(void) {
  if (g_ws_ready) return true;
  if (g_ws_failed) return false;
  HMODULE m = LoadLibraryA("ws2_32.dll");
  if (m == NULL) {
    g_ws_failed = true;
    return false;
  }
#define BIND(name) (ws.name = (name##_t)(void *)GetProcAddress(m, #name)) != NULL
  bool ok = BIND(WSAStartup) && BIND(WSAGetLastError) && BIND(socket) && BIND(connect) && BIND(send) && BIND(recv) &&
            BIND(closesocket) && BIND(ioctlsocket) && BIND(select) && BIND(getsockopt) && BIND(setsockopt) &&
            BIND(htons);
#undef BIND
  ws.WSAFDIsSet = (WSAFDIsSet_t)(void *)GetProcAddress(m, "__WSAFDIsSet");
  WSADATA wsa;
  if (!ok || ws.WSAFDIsSet == NULL || ws.WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    g_ws_failed = true;
    return false;
  }
  g_ws_ready = true;
  return true;
}

static void close_socket(SOCKET *s) {
  if (*s != INVALID_SOCKET) {
    ws.closesocket(*s);
    *s = INVALID_SOCKET;
  }
}

static void close_locked(void) {
  close_socket(&g_sock);
}

static bool send_all(SOCKET s, const char *data, uint32_t len) {
  while (len > 0) {
    int n = ws.send(s, data, len > 0x10000000 ? 0x10000000 : (int)len, 0);
    if (n == SOCKET_ERROR || n == 0) return false;
    data += n;
    len -= (uint32_t)n;
  }
  return true;
}

static void put_u16(char *p, uint32_t v) {
  p[0] = (char)(v & 0xff);
  p[1] = (char)((v >> 8) & 0xff);
}

static void put_u32(char *p, uint32_t v) {
  put_u16(p, v & 0xffff);
  put_u16(p + 2, v >> 16);
}

static uint32_t get_u32(const char *p) {
  const unsigned char *u = (const unsigned char *)p;
  return u[0] | ((uint32_t)u[1] << 8) | ((uint32_t)u[2] << 16) | ((uint32_t)u[3] << 24);
}

static bool send_frame_on(SOCKET s, char type, const char *payload, uint32_t len) {
  char header[5];
  header[0] = type;
  put_u32(header + 1, len);
  return send_all(s, header, sizeof header) && (len == 0 || send_all(s, payload, len));
}

static bool send_frame_locked(char type, const char *payload, uint32_t len) {
  return send_frame_on(g_sock, type, payload, len);
}

// Connect with a short timeout and present the helper's token (read from its marker): the socket, or
// INVALID_SOCKET. Only tried while the marker is fresh, so a dead helper costs no connect at all and a hung one at
// most a quarter second. Called with g_lock held (it loads Winsock).
static SOCKET open_as_locked(const char *token, uint32_t token_len) {
  if (!helper_listening()) return INVALID_SOCKET;
  if (token_len == 0) return INVALID_SOCKET;
  if (!load_winsock_locked()) return INVALID_SOCKET;
  SOCKET s = ws.socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) return INVALID_SOCKET;

  struct sockaddr_in addr;
  sml_zero(&addr, sizeof addr);
  addr.sin_family = AF_INET;
  addr.sin_port = ws.htons(helper_port());
  addr.sin_addr.s_addr = 0x0100007f;  // 127.0.0.1 in network order

  u_long nonblocking = 1;
  if (ws.ioctlsocket(s, FIONBIO, &nonblocking) != 0) {
    ws.closesocket(s);
    return INVALID_SOCKET;
  }
  int rc = ws.connect(s, (struct sockaddr *)&addr, sizeof addr);
  if (rc == SOCKET_ERROR && ws.WSAGetLastError() != WSAEWOULDBLOCK) {
    ws.closesocket(s);
    return INVALID_SOCKET;
  }
  if (rc == SOCKET_ERROR) {
    fd_set wfds, efds;
    wfds.fd_count = 1;
    wfds.fd_array[0] = s;
    efds.fd_count = 1;
    efds.fd_array[0] = s;
    struct timeval tv = {0, CONNECT_TIMEOUT_MS * 1000};
    if (ws.select(0, NULL, &wfds, &efds, &tv) <= 0 || ws.WSAFDIsSet(s, &efds)) {
      ws.closesocket(s);
      return INVALID_SOCKET;
    }
    int err = 0;
    int len = sizeof err;
    if (ws.getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) != 0 || err != 0) {
      ws.closesocket(s);
      return INVALID_SOCKET;
    }
  }
  nonblocking = 0;
  if (ws.ioctlsocket(s, FIONBIO, &nonblocking) != 0) {
    ws.closesocket(s);
    return INVALID_SOCKET;
  }

  // Small frames must leave at once, not wait for Nagle to batch them. A helper that stops reading (paused,
  // hung) must not hold the game's speaking thread: a send that cannot finish in a second gives up. Neither
  // option failing breaks speech, so a failure is not fatal.
  BOOL nodelay = TRUE;
  ws.setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);
  DWORD send_timeout = SEND_TIMEOUT_MS;
  ws.setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&send_timeout, sizeof send_timeout);
  if (!send_frame_on(s, 'A', token, token_len)) {
    ws.closesocket(s);
    return INVALID_SOCKET;
  }
  return s;
}

static SOCKET open_locked(void) {
  char token[MAX_TOKEN];
  return open_as_locked(token, read_token(token, sizeof token));
}

static bool connect_locked(void) {
  if (g_sock == INVALID_SOCKET) g_sock = open_locked();
  return g_sock != INVALID_SOCKET;
}


// The helper sends nothing unasked, so a readable socket is one it closed (it restarted or quit). Checked before
// each send: a send into a closed connection succeeds locally and the line would be lost.
static bool peer_closed(SOCKET s) {
  fd_set rfds;
  rfds.fd_count = 1;
  rfds.fd_array[0] = s;
  struct timeval tv = {0, 0};
  return ws.select(0, &rfds, NULL, NULL, &tv) != 0;
}

static bool peer_closed_locked(void) {
  return peer_closed(g_sock);
}

// Send one frame; on a broken connection (the helper restarted), reconnect once and resend.
static bool send_frame(char type, const char *payload, uint32_t len) {
  bool ok = false;
  EnterCriticalSection(&g_lock);
  if (g_sock != INVALID_SOCKET && peer_closed_locked()) close_locked();
  for (int attempt = 0; attempt < 2 && !ok; ++attempt) {
    if (!connect_locked()) break;
    ok = send_frame_locked(type, payload, len);
    if (!ok) close_locked();
  }
  LeaveCriticalSection(&g_lock);
  return ok;
}

bool sml_speak_utf8(const char *text, uint32_t len) {
  if (text == NULL) return false;
  if (len == 0) return true;
  if (len > SML_MAX_TEXT_BYTES) {
    len = SML_MAX_TEXT_BYTES;
    while (len > 0 && ((unsigned char)text[len] & 0xc0) == 0x80) --len;  // not inside a UTF-8 sequence
  }
  return send_frame('S', text, len);
}

bool sml_speak_utf16(const wchar_t *text) {
  if (text == NULL) return false;
  // Convert at most what fits: SML_MAX_TEXT_BYTES of UTF-8 is at most that many UTF-16 units, and a unit
  // becomes at most three bytes. Cut the input on a whole character so a surrogate pair is never split.
  int units = 0;
  while (text[units] != 0 && units < SML_MAX_TEXT_BYTES) ++units;
  if (units == 0) return true;
  if (text[units] != 0 && text[units - 1] >= 0xD800 && text[units - 1] <= 0xDBFF) --units;
  HANDLE heap = GetProcessHeap();
  int room = units * 3;
  char *utf8 = (char *)HeapAlloc(heap, 0, (SIZE_T)room);
  if (utf8 == NULL) return false;
  int n = WideCharToMultiByte(CP_UTF8, 0, text, units, utf8, room, NULL, NULL);
  bool ok = n > 0 && sml_speak_utf8(utf8, (uint32_t)n);
  HeapFree(heap, 0, utf8);
  return ok;
}

bool sml_stop(void) {
  return send_frame('X', NULL, 0);
}

// ---- rendering ----

typedef enum { FRAME_OK, FRAME_TIMEOUT, FRAME_CLOSED, FRAME_TOO_LONG } frame_status;

static frame_status recv_all(SOCKET s, char *data, uint32_t len) {
  while (len > 0) {
    int n = ws.recv(s, data, (int)len, 0);
    if (n == SOCKET_ERROR) return ws.WSAGetLastError() == WSAETIMEDOUT ? FRAME_TIMEOUT : FRAME_CLOSED;
    if (n == 0) return FRAME_CLOSED;
    data += n;
    len -= (uint32_t)n;
  }
  return FRAME_OK;
}

// One frame into g_answer: its type and length, or why there is none: nothing within timeout_ms, the connection
// closed or broke, or a frame too long for any answer.
static frame_status recv_frame(SOCKET s, char *type, uint32_t *len, DWORD timeout_ms) {
  ws.setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout_ms, sizeof timeout_ms);
  char header[5];
  frame_status status = recv_all(s, header, sizeof header);
  if (status != FRAME_OK) return status;
  *type = header[0];
  *len = get_u32(header + 1);
  return *len <= MAX_ANSWER_FRAME ? recv_all(s, g_answer, *len) : FRAME_TOO_LONG;
}

static bool same_bytes(const char *a, const char *b, uint32_t n) {
  while (n--)
    if (*a++ != *b++) return false;
  return true;
}

// The render connection: opened on first use, and asked once what the helper can do. False when no helper could
// be reached or it did not answer; true with g_render_caps set otherwise. A helper that cannot render is
// remembered by its token and not asked again (each asking costs it a connection and a warning in its log) until
// another helper, with another token, takes its place. With g_render_lock held.
static bool render_connect(void) {
  if (g_render_sock != INVALID_SOCKET) return true;
  if (g_answer == NULL) {
    g_answer = (char *)HeapAlloc(GetProcessHeap(), 0, MAX_ANSWER_FRAME);
    if (g_answer == NULL) return false;
  }
  char token[MAX_TOKEN];
  uint32_t token_len = read_token(token, sizeof token);
  if (token_len > 0 && token_len == g_no_render_len && same_bytes(token, g_no_render_token, token_len)) {
    if (!helper_listening()) return false;
    g_render_caps = 0;
    return true;
  }
  EnterCriticalSection(&g_lock);
  SOCKET s = open_as_locked(token, token_len);
  LeaveCriticalSection(&g_lock);
  if (s == INVALID_SOCKET) return false;
  char version[4];
  put_u32(version, PROTOCOL_VERSION);
  char type;
  uint32_t len;
  if (!send_frame_on(s, 'V', version, sizeof version)) {
    ws.closesocket(s);
    return false;
  }
  frame_status status = recv_frame(s, &type, &len, VERSION_TIMEOUT_MS);
  if (status == FRAME_TIMEOUT) {  // connected, but the helper is not answering: as good as unreachable
    ws.closesocket(s);
    return false;
  }
  // A helper from before rendering drops the connection at the unknown frame: no answer, and no rendering.
  if (status != FRAME_OK || type != 'V' || len < 8) {
    ws.closesocket(s);
    sml_copy(g_no_render_token, token, token_len);
    g_no_render_len = token_len;
    g_render_caps = 0;
    return true;  // reachable, but cannot render; the caller sees no CAP_RENDER
  }
  g_render_caps = get_u32(g_answer + 4);
  g_render_sock = s;
  return true;
}

// Send the request and read its answer into the sink. Drops the connection on any failure. Sets *retry when the
// helper closed the connection before any of the answer arrived (it restarted or quit): the request can go again
// on a new connection. A helper that is only slow is not asked twice; its answer would take twice as long.
static sml_render_result render_on(const char *request, uint32_t request_len, uint32_t id, sml_pcm_sink sink,
                                   void *context, bool *retry) {
  SOCKET s = g_render_sock;
  bool answered = false;
  *retry = false;
  if (peer_closed(s) || !send_frame_on(s, 'R', request, request_len)) {
    close_socket(&g_render_sock);
    *retry = true;
    return SML_RENDER_BROKEN;
  }
  for (;;) {
    char type;
    uint32_t len;
    frame_status status = recv_frame(s, &type, &len, RENDER_TIMEOUT_MS);
    if (status != FRAME_OK || len < 4 || get_u32(g_answer) != id || (type != 'P' && type != 'E')) {
      close_socket(&g_render_sock);
      *retry = status == FRAME_CLOSED && !answered;
      return SML_RENDER_BROKEN;
    }
    answered = true;
    if (type == 'E') {
      sml_debug("sommelier: the helper could not render a line");
      return SML_RENDER_FAILED;
    }
    if (len == 4) return SML_RENDER_OK;
    if (!sink(context, g_answer + 4, len - 4)) {
      close_socket(&g_render_sock);  // the rest of the answer is still coming; a new connection is simpler
      return SML_RENDER_ABANDONED;
    }
  }
}

sml_render_result sml_render_utf8(const char *text, uint32_t text_len, const char *voice, uint32_t voice_len,
                                  int rate, const sml_pcm_format *format, sml_pcm_sink sink, void *context) {
  if (text == NULL || format == NULL || sink == NULL) return SML_RENDER_FAILED;
  if (voice == NULL) voice_len = 0;
  if (voice_len > MAX_VOICE_BYTES) return SML_RENDER_FAILED;
  if (text_len > SML_MAX_TEXT_BYTES) {
    text_len = SML_MAX_TEXT_BYTES;
    while (text_len > 0 && ((unsigned char)text[text_len] & 0xc0) == 0x80) --text_len;
  }
  uint32_t request_len = 18 + voice_len + text_len;
  char *request = (char *)HeapAlloc(GetProcessHeap(), 0, request_len);
  if (request == NULL) return SML_RENDER_FAILED;
  sml_render_result result = SML_RENDER_UNREACHABLE;
  EnterCriticalSection(&g_render_lock);
  uint32_t id = ++g_render_id;
  put_u32(request, id);
  put_u32(request + 4, format->samples_per_sec);
  put_u16(request + 8, format->bits_per_sample);
  put_u16(request + 10, format->channels);
  put_u32(request + 12, (uint32_t)rate);
  put_u16(request + 16, voice_len);
  if (voice_len > 0) sml_copy(request + 18, voice, voice_len);
  if (text_len > 0) sml_copy(request + 18 + voice_len, text, text_len);
  // A connection the helper closed (it restarted) fails before any answer: try once more on a new one.
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!render_connect()) {
      result = SML_RENDER_UNREACHABLE;
      break;
    }
    if (!(g_render_caps & CAP_RENDER)) {
      result = SML_RENDER_UNSUPPORTED;
      break;
    }
    bool retry;
    result = render_on(request, request_len, id, sink, context, &retry);
    if (!retry) break;
  }
  LeaveCriticalSection(&g_render_lock);
  HeapFree(GetProcessHeap(), 0, request);
  return result;
}

// The first max_units UTF-16 units of text (fewer if that would split a surrogate pair) as UTF-8 on the heap, up
// to three bytes a unit; NULL on failure. Cutting to a byte limit is the caller's.
static char *to_utf8(const wchar_t *text, uint32_t max_units, uint32_t *out_len) {
  int units = 0;
  while (text[units] != 0 && (uint32_t)units < max_units) ++units;
  if (text[units] != 0 && units > 0 && text[units - 1] >= 0xD800 && text[units - 1] <= 0xDBFF) --units;
  int room = units * 3 + 1;
  char *utf8 = (char *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)room);
  if (utf8 == NULL) return NULL;
  int n = units == 0 ? 0 : WideCharToMultiByte(CP_UTF8, 0, text, units, utf8, room, NULL, NULL);
  if (units > 0 && n <= 0) {
    HeapFree(GetProcessHeap(), 0, utf8);
    return NULL;
  }
  *out_len = (uint32_t)n;
  return utf8;
}

sml_render_result sml_render_utf16(const wchar_t *text, const wchar_t *voice, int rate, const sml_pcm_format *format,
                                   sml_pcm_sink sink, void *context) {
  if (text == NULL) return SML_RENDER_FAILED;
  uint32_t text_len = 0, voice_len = 0;
  char *text8 = to_utf8(text, SML_MAX_TEXT_BYTES, &text_len);
  if (text8 == NULL) return SML_RENDER_FAILED;
  char *voice8 = NULL;
  if (voice != NULL && voice[0] != 0) {
    voice8 = to_utf8(voice, MAX_VOICE_BYTES / 3, &voice_len);
    if (voice8 == NULL) {
      HeapFree(GetProcessHeap(), 0, text8);
      return SML_RENDER_FAILED;
    }
  }
  sml_render_result result = sml_render_utf8(text8, text_len, voice8, voice_len, rate, format, sink, context);
  HeapFree(GetProcessHeap(), 0, text8);
  if (voice8 != NULL) HeapFree(GetProcessHeap(), 0, voice8);
  return result;
}

// ---- speech a caller waits for ----

// About how long a screen reader or voice takes to say a line, for a helper that cannot report it: a quarter second to
// start, then 17 characters a second (a little over 200 words a minute).
static ULONGLONG estimate_ms(uint32_t chars) {
  return 250 + (ULONGLONG)chars * 1000 / 17;
}

// One frame on the render connection, with g_render_lock held: false when it could not be sent. A connection the
// helper closed (it restarted) is replaced once.
static bool request_send(char type, const char *payload, uint32_t len) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!render_connect() || !(g_render_caps & CAP_SPEECH_STATUS)) return false;
    if (!peer_closed(g_render_sock) && send_frame_on(g_render_sock, type, payload, len)) return true;
    close_socket(&g_render_sock);
  }
  return false;
}

// Whether the helper can say when speech is done; with g_render_lock held.
static bool status_capable(void) {
  return render_connect() && (g_render_caps & CAP_SPEECH_STATUS);
}

bool sml_say_utf16(const wchar_t *text) {
  if (text == NULL) return false;
  uint32_t len = 0;
  char *utf8 = to_utf8(text, SML_MAX_TEXT_BYTES, &len);
  if (utf8 == NULL) return false;
  if (len > SML_MAX_TEXT_BYTES) {
    len = SML_MAX_TEXT_BYTES;
    while (len > 0 && ((unsigned char)utf8[len] & 0xc0) == 0x80) --len;
  }
  uint32_t chars = 0;
  for (uint32_t i = 0; i < len; ++i)
    if (((unsigned char)utf8[i] & 0xc0) != 0x80) ++chars;
  bool ok = true;
  if (len > 0) {
    EnterCriticalSection(&g_render_lock);
    if (status_capable()) {
      ok = request_send('S', utf8, len);
    } else {
      // A helper from before speech status: the speaking connection, and an estimate of when the line ends.
      ok = sml_speak_utf8(utf8, len);
      if (ok) {
        ULONGLONG now = GetTickCount64();
        g_said_until = (g_said_until > now ? g_said_until : now) + estimate_ms(chars);
      }
    }
    LeaveCriticalSection(&g_render_lock);
  }
  HeapFree(GetProcessHeap(), 0, utf8);
  return ok;
}

bool sml_say_stop(void) {
  EnterCriticalSection(&g_render_lock);
  bool ok = status_capable() ? request_send('X', NULL, 0) : sml_stop();
  g_said_until = 0;
  LeaveCriticalSection(&g_render_lock);
  return ok;
}

bool sml_said(void) {
  bool done = true;
  EnterCriticalSection(&g_render_lock);
  if (status_capable()) {
    if (request_send('Q', NULL, 0)) {
      char type;
      uint32_t len;
      frame_status status = recv_frame(g_render_sock, &type, &len, STATUS_TIMEOUT_MS);
      if (status == FRAME_OK && type == 'Q' && len >= 4) {
        done = get_u32(g_answer) == 0;
      } else {
        close_socket(&g_render_sock);  // no answer, or not this one: start again on a new connection
      }
    }
    // A helper that could not be asked has gone, and its speech with it: done.
  } else {
    done = GetTickCount64() >= g_said_until;
  }
  LeaveCriticalSection(&g_render_lock);
  return done;
}

void sml_attach(void) {
  InitializeCriticalSection(&g_lock);
  InitializeCriticalSection(&g_render_lock);
}

void sml_detach(void *reserved) {
  // Only on FreeLibrary: at process exit other threads are already gone and Winsock may be torn down.
  if (reserved != NULL) return;
  if (g_ws_ready) {
    close_locked();
    close_socket(&g_render_sock);
  }
  if (g_answer != NULL) HeapFree(GetProcessHeap(), 0, g_answer);
  DeleteCriticalSection(&g_render_lock);
  DeleteCriticalSection(&g_lock);
}
