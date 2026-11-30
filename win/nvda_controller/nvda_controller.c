// nvdaControllerClient{32,64,}.dll: NVDA's controller client, answered by the Sommelier helper on the Mac.
//
// Tolk, BGT, NVGT, accessible_output2 and most other screen reader libraries reach NVDA by loading NVDA's
// controller client DLL from the program's folder and calling it. Under Wine there is no NVDA, so they fall
// through to SAPI or to nothing. This DLL takes the real one's place: same file name, same exports, and it
// hands the text to the Sommelier client core (win/common), which sends it to the Mac helper.
//
// The real client is kept beside it as <name>.orig. When this DLL finds itself on real Windows (no Wine), it
// loads that file and passes every call through, so a game folder shared with a Windows machine keeps
// working there with real NVDA.
//
// Several libraries (Tolk, NVGT, BGT) also look for NVDA's main window, class "wxWindowClassNR" titled
// "NVDA", before they believe testIfRunning. So under Wine, with Sommelier installed, loading this DLL
// creates that window, hidden, unless one exists already (see DllMain for which threads own it). The DLL
// pins itself in memory, so the window's procedure stays put when a library unloads it.
//
// The exports match NVDA's nvdaController.idl (NVDA 2024 and later, all three interfaces). They are __stdcall,
// exported without decoration, as the real 32-bit DLL does.
#include "../common/sommelier_client.h"

#define NVDA_API __declspec(dllexport)

typedef unsigned long error_status_t;
typedef unsigned char boolean;
typedef error_status_t(__stdcall *mark_callback_t)(const wchar_t *mark);
typedef error_status_t(__stdcall *fn_void_t)(void);
typedef error_status_t(__stdcall *fn_text_t)(const wchar_t *);
typedef error_status_t(__stdcall *fn_pid_t)(unsigned long *);
typedef error_status_t(__stdcall *fn_speaking_t)(boolean *);
typedef error_status_t(__stdcall *fn_callback_t)(mark_callback_t);
typedef error_status_t(__stdcall *fn_ssml_t)(const wchar_t *, int, int, boolean);

static HMODULE g_self;
static bool g_wine;  // running under Wine, where this DLL answers instead of passing calls on

// --- The real client, on real Windows ----------------------------------------------------------------------

static HMODULE g_orig;
static INIT_ONCE g_orig_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK load_orig(PINIT_ONCE once, PVOID param, PVOID *context) {
  (void)once, (void)param, (void)context;
  wchar_t path[MAX_PATH + 8];
  DWORD n = GetModuleFileNameW(g_self, path, MAX_PATH);
  if (n > 0 && n < MAX_PATH) {
    static const wchar_t suffix[] = L".orig";
    sml_copy(path + n, suffix, sizeof suffix);
    g_orig = LoadLibraryW(path);
  }
  return TRUE;
}

static FARPROC orig(const char *name) {
  InitOnceExecuteOnce(&g_orig_once, load_orig, NULL, NULL);
  return g_orig != NULL ? GetProcAddress(g_orig, name) : NULL;
}

#define PASS_ON(name, type, ...)                                    \
  do {                                                              \
    type real = (type)(void *)orig(name);                           \
    return real != NULL ? real(__VA_ARGS__) : RPC_S_SERVER_UNAVAILABLE; \
  } while (0)

// --- The NVDA window, under Wine ---------------------------------------------------------------------------

typedef ATOM(WINAPI *RegisterClassW_t)(const WNDCLASSW *);
typedef HWND(WINAPI *CreateWindowExW_t)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE,
                                         LPVOID);
typedef LRESULT(WINAPI *DefWindowProcW_t)(HWND, UINT, WPARAM, LPARAM);
typedef BOOL(WINAPI *GetMessageW_t)(LPMSG, HWND, UINT, UINT);
typedef LRESULT(WINAPI *DispatchMessageW_t)(const MSG *);
typedef HWND(WINAPI *FindWindowW_t)(LPCWSTR, LPCWSTR);
typedef BOOL(WINAPI *DestroyWindow_t)(HWND);

static DefWindowProcW_t g_def_window_proc;
static HANDLE g_window_ready;      // set once the window thread's window exists or the attempt has failed
static HWND g_window;              // the window thread's window, valid once g_window_ready is set
static HWND g_bridge;              // the loading thread's window, until that thread retires it
static DWORD g_bridge_thread;      // the thread that owns g_bridge
static DestroyWindow_t g_destroy_window;

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  return g_def_window_proc(hwnd, msg, wp, lp);
}

// Create the hidden NVDA window with the given user32, unless one exists other than `mine` (this DLL's
// bridge window). The window belongs to the calling thread. Returns it, or NULL when none was created.
static HWND create_window(HMODULE user32, HWND mine) {
  RegisterClassW_t register_class = (RegisterClassW_t)(void *)GetProcAddress(user32, "RegisterClassW");
  CreateWindowExW_t create = (CreateWindowExW_t)(void *)GetProcAddress(user32, "CreateWindowExW");
  FindWindowW_t find_window = (FindWindowW_t)(void *)GetProcAddress(user32, "FindWindowW");
  g_def_window_proc = (DefWindowProcW_t)(void *)GetProcAddress(user32, "DefWindowProcW");
  g_destroy_window = (DestroyWindow_t)(void *)GetProcAddress(user32, "DestroyWindow");
  if (!register_class || !create || !find_window || !g_def_window_proc) return NULL;
  HWND found = find_window(L"wxWindowClassNR", L"NVDA");
  if (found != NULL && found != mine) return NULL;
  WNDCLASSW wc;
  sml_zero(&wc, sizeof wc);
  wc.lpfnWndProc = window_proc;
  wc.hInstance = g_self;
  wc.lpszClassName = L"wxWindowClassNR";
  register_class(&wc);  // fails harmlessly if the class exists already
  // A plain top-level window, never shown: FindWindow does not see message-only windows.
  return create(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"wxWindowClassNR", L"NVDA", WS_POPUP, 0, 0, 0, 0, NULL, NULL,
                g_self, NULL);
}

// The window's lasting home: a thread of this DLL's own that never exits and keeps the window's messages
// moving. It loads user32 itself, off the loader lock, in case the program had not.
static DWORD WINAPI window_thread(LPVOID unused) {
  (void)unused;
  HMODULE user32 = LoadLibraryA("user32.dll");
  g_window = user32 != NULL ? create_window(user32, g_bridge) : NULL;
  SetEvent(g_window_ready);
  if (g_window == NULL) return 0;
  GetMessageW_t get_message = (GetMessageW_t)(void *)GetProcAddress(user32, "GetMessageW");
  DispatchMessageW_t dispatch_message = (DispatchMessageW_t)(void *)GetProcAddress(user32, "DispatchMessageW");
  if (!get_message || !dispatch_message) return 0;
  MSG msg;
  while (get_message(&msg, NULL, 0, 0) > 0) dispatch_message(&msg);
  return 0;
}

static bool under_wine(void) {
  HMODULE ntdll = GetModuleHandleA("ntdll.dll");
  return ntdll != NULL && GetProcAddress(ntdll, "wine_get_version") != NULL;
}

// The first call waits briefly for the window, so a library that checks for it right after loading this DLL
// (before the thread has run) still finds it.
static void wait_for_window(void) {
  if (g_window_ready != NULL) WaitForSingleObject(g_window_ready, 500);
}

// The bridge window is only for the moment between loading and the window thread's start. Once that
// thread's window exists, the loading thread drops the bridge the next time it calls in, so the process is
// not left with a window on a thread that may never read its messages. A window can only be destroyed by
// its own thread; if the loading thread exits first, Windows destroys the bridge with it.
static void retire_bridge(void) {
  if (g_bridge == NULL || GetCurrentThreadId() != g_bridge_thread || g_destroy_window == NULL) return;
  if (WaitForSingleObject(g_window_ready, 0) != WAIT_OBJECT_0 || g_window == NULL) return;
  g_destroy_window(g_bridge);
  g_bridge = NULL;
}

// Every export does this first under Wine.
static void wine_call(void) {
  wait_for_window();
  retire_bridge();
}

// --- Exports -----------------------------------------------------------------------------------------------

NVDA_API error_status_t __stdcall nvdaController_testIfRunning(void) {
  sml_debug("sommelier nvda: testIfRunning");
  if (!g_wine) PASS_ON("nvdaController_testIfRunning", fn_void_t);
  wine_call();
  return sml_installed() ? 0 : RPC_S_SERVER_UNAVAILABLE;
}

NVDA_API error_status_t __stdcall nvdaController_speakText(const wchar_t *text) {
  sml_debug("sommelier nvda: speakText");
  if (!g_wine) PASS_ON("nvdaController_speakText", fn_text_t, text);
  wine_call();
  if (text == NULL) return 0;
  return sml_speak_utf16(text) ? 0 : RPC_S_SERVER_UNAVAILABLE;
}

NVDA_API error_status_t __stdcall nvdaController_cancelSpeech(void) {
  sml_debug("sommelier nvda: cancelSpeech");
  if (!g_wine) PASS_ON("nvdaController_cancelSpeech", fn_void_t);
  wine_call();
  return sml_stop() ? 0 : RPC_S_SERVER_UNAVAILABLE;
}

// Accepted and dropped: no braille display is reachable from here.
NVDA_API error_status_t __stdcall nvdaController_brailleMessage(const wchar_t *message) {
  sml_debug("sommelier nvda: brailleMessage");
  if (!g_wine) PASS_ON("nvdaController_brailleMessage", fn_text_t, message);
  wine_call();
  return sml_installed() ? 0 : RPC_S_SERVER_UNAVAILABLE;
}

NVDA_API error_status_t __stdcall nvdaController_getProcessId(unsigned long *pid) {
  sml_debug("sommelier nvda: getProcessId");
  if (!g_wine) PASS_ON("nvdaController_getProcessId", fn_pid_t, pid);
  wine_call();
  if (!sml_installed()) return RPC_S_SERVER_UNAVAILABLE;
  if (pid != NULL) *pid = GetCurrentProcessId();
  return 0;
}

NVDA_API error_status_t __stdcall nvdaController_isSpeaking(boolean *speaking) {
  sml_debug("sommelier nvda: isSpeaking");
  if (!g_wine) PASS_ON("nvdaController_isSpeaking", fn_speaking_t, speaking);
  wine_call();
  if (!sml_installed()) return RPC_S_SERVER_UNAVAILABLE;
  if (speaking != NULL) *speaking = 0;  // not known on this side; never claim speech that may have ended
  return 0;
}

// Marks are never reached: the helper speaks plain text.
NVDA_API error_status_t __stdcall nvdaController_setOnSsmlMarkReachedCallback(mark_callback_t callback) {
  sml_debug("sommelier nvda: setOnSsmlMarkReachedCallback");
  if (!g_wine)
    PASS_ON("nvdaController_setOnSsmlMarkReachedCallback", fn_callback_t, callback);
  wine_call();
  return 0;
}

// The text of an SSML document: tags dropped, the five named entities and numeric references decoded.
static uint32_t ssml_text(const wchar_t *ssml, wchar_t *out, uint32_t room) {
  uint32_t n = 0;
  for (const wchar_t *p = ssml; *p != 0 && n + 1 < room; ++p) {
    if (*p == L'<') {
      while (*p != 0 && *p != L'>') ++p;
      if (*p == 0) break;
      if (n > 0 && out[n - 1] != L' ') out[n++] = L' ';  // a tag can separate words (<break/>, <s>)
      continue;
    }
    if (*p == L'&') {
      const wchar_t *e = p + 1;
      unsigned long code = 0;
      bool ok = false;
      if (*e == L'#') {
        ++e;
        bool hex = (*e == L'x' || *e == L'X');
        if (hex) ++e;
        const wchar_t *digits = e;
        for (; *e != 0 && *e != L';' && e - digits < 8; ++e) {
          unsigned d;
          if (*e >= L'0' && *e <= L'9') d = *e - L'0';
          else if (hex && *e >= L'a' && *e <= L'f') d = *e - L'a' + 10;
          else if (hex && *e >= L'A' && *e <= L'F') d = *e - L'A' + 10;
          else break;
          code = code * (hex ? 16 : 10) + d;
        }
        ok = *e == L';' && e > digits && code > 0 && code <= 0x10FFFF && (code < 0xD800 || code > 0xDFFF);
      } else {
        static const struct { const wchar_t *name; wchar_t ch; } entities[] = {
            {L"amp;", L'&'}, {L"lt;", L'<'}, {L"gt;", L'>'}, {L"quot;", L'"'}, {L"apos;", L'\''}};
        for (unsigned i = 0; i < sizeof entities / sizeof entities[0] && !ok; ++i) {
          const wchar_t *a = e, *b = entities[i].name;
          while (*b != 0 && *a == *b) ++a, ++b;
          if (*b == 0) {
            code = entities[i].ch;
            e = a - 1;
            ok = true;
          }
        }
      }
      if (ok && code > 0xFFFF && n + 2 < room) {  // outside the BMP: a surrogate pair
        code -= 0x10000;
        out[n++] = (wchar_t)(0xD800 + (code >> 10));
        out[n++] = (wchar_t)(0xDC00 + (code & 0x3FF));
        p = e;
        continue;
      }
      if (ok && code <= 0xFFFF) {
        out[n++] = (wchar_t)code;
        p = e;
        continue;
      }
    }
    out[n++] = *p;
  }
  out[n] = 0;
  return n;
}

NVDA_API error_status_t __stdcall nvdaController_speakSsml(const wchar_t *ssml, int symbol_level, int priority,
                                                           boolean asynchronous) {
  sml_debug("sommelier nvda: speakSsml");
  if (!g_wine)
    PASS_ON("nvdaController_speakSsml", fn_ssml_t, ssml,
            symbol_level, priority, asynchronous);
  wine_call();
  if (ssml == NULL) return 0;
  uint32_t len = 0;
  while (ssml[len] != 0 && len < SML_MAX_TEXT_BYTES) ++len;
  HANDLE heap = GetProcessHeap();
  wchar_t *text = (wchar_t *)HeapAlloc(heap, 0, (len + 1) * sizeof(wchar_t));
  if (text == NULL) return RPC_S_SERVER_UNAVAILABLE;
  ssml_text(ssml, text, len + 1);
  bool ok = sml_speak_utf16(text);
  HeapFree(heap, 0, text);
  return ok ? 0 : RPC_S_SERVER_UNAVAILABLE;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(inst);
    g_self = inst;
    sml_attach();
    g_wine = under_wine();
    if (g_wine && sml_installed()) {
      // Stay loaded for the life of the process: the window's procedure is this DLL's code.
      HMODULE pinned;
      GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                         (LPCWSTR)(void *)&DllMain, &pinned);
      // Libraries look for the window right after loading this DLL, and a thread started here cannot run
      // until the load is over. So a program that has user32 loaded (every game, and Tolk, which imports it)
      // gets a bridge window now, on the loading thread. The window thread then makes the lasting one, which
      // survives the loading thread and always has its messages read (see retire_bridge). The first call
      // waits briefly for it.
      HMODULE user32 = GetModuleHandleA("user32.dll");
      if (user32 != NULL) {
        g_bridge = create_window(user32, NULL);
        g_bridge_thread = GetCurrentThreadId();
        if (g_bridge == NULL) return TRUE;  // another NVDA window exists: nothing to make
      }
      g_window_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
      HANDLE t = g_window_ready != NULL ? CreateThread(NULL, 0, window_thread, NULL, 0, NULL) : NULL;
      if (t != NULL) {
        CloseHandle(t);
      } else if (g_window_ready != NULL) {
        SetEvent(g_window_ready);
      }
    }
  } else if (reason == DLL_PROCESS_DETACH) {
    // The real client, if loaded, is left to the process: FreeLibrary is not safe from DllMain.
    sml_detach(reserved);
  }
  return TRUE;
}
