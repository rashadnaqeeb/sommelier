// sommelier_nvda.exe: NVDA's controller server, as a Windows service in a bottle, answered by the Sommelier helper.
//
// NVDA's controller client DLL talks to NVDA over RPC, on ncalrpc at the endpoint "NvdaCtlr.<session>.<desktop>"
// (the older client: plain "NvdaCtlr"). Sommelier replaces that DLL where a game ships one (win/nvda_controller),
// but some callers carry the client inside themselves: Prism builds from before 0.16.6 with no Orca backend (the
// Prismatoid build, Bits and Chips') pick NVDA under Wine, find nobody at the endpoint, and lose every line. This
// program sits at the endpoints and serves NVDA's three interfaces (nvdaController.idl, compiled with widl), so
// they reach the helper instead:
//   speakText          'S' on the client core's render connection (sml_say_utf16)
//   cancelSpeech       'X' there (sml_say_stop)
//   isSpeaking         'Q' there (sml_said): one connection for every game in the bottle, so "speaking" means
//                      anything any of them said through this server is still being said
//   speakSsml          'S' with the markup taken out; a synchronous call returns once the line is over
//   testIfRunning      yes whenever Sommelier is installed, as the DLL stand-in answers
//   brailleMessage     accepted and dropped
//   getProcessId       this process
//
// `sommelier bottle` copies it into the bottle (64-bit into system32 in a 64-bit prefix, 32-bit otherwise) and runs
// it with --install, which registers it as an auto-start service and starts it. Wine's services.exe starts
// auto-start services whenever a prefix starts, before the first program runs, and a service is a system process
// to Wine, so it never keeps a prefix running after its programs exit. It listens before it tells the service
// manager it is up. --remove stops it and deletes the service. --console runs it in the foreground (for tests).
// It reaches the helper on the default port: a service has the environment the service manager gives it, not a
// game's, so SOMMELIER_PORT set for one game does not reach it.
// With SOMMELIER_DEBUG set it logs through OutputDebugString.
#include <stdio.h>

#include "../common/sommelier_client.h"
#include "nvdaController.h"

#define SERVICE_NAME L"SommelierNvda"
#define SSML_WAIT_MS 60000  // the longest a synchronous speakSsml waits for its line

static SERVICE_STATUS_HANDLE g_status_handle;
static HANDLE g_stop_event;

// --- RPC ----------------------------------------------------------------------------------------------------

void *__RPC_USER MIDL_user_allocate(size_t size) { return HeapAlloc(GetProcessHeap(), 0, size); }
void __RPC_USER MIDL_user_free(void *p) { HeapFree(GetProcessHeap(), 0, p); }

static error_status_t unavailable(void) { return RPC_S_SERVER_UNAVAILABLE; }

error_status_t __stdcall testIfRunning(void) {
  sml_debug("sommelier nvda server: testIfRunning");
  return sml_installed() ? 0 : unavailable();
}

error_status_t __stdcall speakText(const wchar_t *text) {
  sml_debug("sommelier nvda server: speakText");
  if (text == NULL) return 0;
  return sml_say_utf16(text) ? 0 : unavailable();
}

error_status_t __stdcall cancelSpeech(void) {
  sml_debug("sommelier nvda server: cancelSpeech");
  return sml_say_stop() ? 0 : unavailable();
}

error_status_t __stdcall brailleMessage(const wchar_t *message) {
  (void)message;
  return 0;
}

error_status_t __stdcall getProcessId(unsigned long *pid) {
  if (pid != NULL) *pid = GetCurrentProcessId();
  return 0;
}

// The text of an SSML document: tags dropped (a space where one separated words), the five named entities and
// numeric references decoded. The same as the DLL stand-in's.
static uint32_t ssml_text(const wchar_t *ssml, wchar_t *out, uint32_t room) {
  uint32_t n = 0;
  for (const wchar_t *p = ssml; *p != 0 && n + 1 < room; ++p) {
    if (*p == L'<') {
      while (*p != 0 && *p != L'>') ++p;
      if (*p == 0) break;
      if (n > 0 && out[n - 1] != L' ') out[n++] = L' ';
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
      if (ok && code > 0xFFFF && n + 2 < room) {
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

error_status_t __stdcall speakSsml(const wchar_t *ssml, const SYMBOL_LEVEL symbol_level, const SPEECH_PRIORITY priority,
                                   const boolean asynchronous) {
  (void)symbol_level, (void)priority;
  sml_debug("sommelier nvda server: speakSsml");
  if (ssml == NULL) return 0;
  uint32_t len = 0;
  while (ssml[len] != 0 && len < SML_MAX_TEXT_BYTES) ++len;
  HANDLE heap = GetProcessHeap();
  wchar_t *text = (wchar_t *)HeapAlloc(heap, 0, (len + 1) * sizeof(wchar_t));
  if (text == NULL) return unavailable();
  ssml_text(ssml, text, len + 1);
  bool ok = sml_say_utf16(text);
  HeapFree(heap, 0, text);
  if (!ok) return unavailable();
  // Synchronous: NVDA returns once the sequence is spoken or cancelled. Its marks are never reached.
  for (ULONGLONG until = GetTickCount64() + SSML_WAIT_MS; !asynchronous && GetTickCount64() < until && !sml_said();)
    Sleep(50);
  return 0;
}

error_status_t __stdcall onSsmlMarkReached(const wchar_t *mark) {
  (void)mark;
  return 0;
}

error_status_t __stdcall isSpeaking(boolean *speaking) {
  if (speaking != NULL) *speaking = sml_said() ? 0 : 1;
  return 0;
}

// Clients look for "NvdaCtlr.<session>.<desktop>", from their own session and desktop (the oldest client: plain
// "NvdaCtlr"). Wine gives every program session 1. The desktop is "Default" for a program run with wineloader (as
// NotProton runs Steam games) and "root" for one run with CrossOver's wine command; one in a Wine virtual desktop
// has that desktop's name. So the server listens at those two from the start, and every couple of seconds adds the
// name of any other desktop that has appeared in the interactive window station.
static DWORD g_session = 1;

static void use_endpoint(const wchar_t *desktop) {
  wchar_t name[300];
  if (desktop == NULL) {
    lstrcpyW(name, L"NvdaCtlr");
  } else {
    if (lstrlenW(desktop) > 256) return;
    wsprintfW(name, L"NvdaCtlr.%lu.%s", g_session, desktop);
  }
  RPC_STATUS st = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_WSTR)name, NULL);
  if (st != RPC_S_OK && st != RPC_S_DUPLICATE_ENDPOINT) sml_debug("sommelier nvda server: an endpoint could not be used");
}

#define MAX_DESKTOPS 32
static wchar_t g_desktops[MAX_DESKTOPS][64];
static int g_desktop_count;

static BOOL CALLBACK note_desktop(LPWSTR desktop, LPARAM param) {
  (void)param;
  if (lstrlenW(desktop) >= 64) return TRUE;
  for (int i = 0; i < g_desktop_count; ++i)
    if (lstrcmpiW(g_desktops[i], desktop) == 0) return TRUE;
  if (g_desktop_count == MAX_DESKTOPS) return FALSE;
  lstrcpyW(g_desktops[g_desktop_count++], desktop);
  use_endpoint(desktop);
  return TRUE;
}

static DWORD WINAPI watch_desktops(void *param) {
  (void)param;
  do {
    HWINSTA station = OpenWindowStationW(L"WinSta0", FALSE, WINSTA_ENUMDESKTOPS);
    if (station != NULL) {
      EnumDesktopsW(station, note_desktop, 0);
      CloseWindowStation(station);
    }
  } while (WaitForSingleObject(g_stop_event, 2000) == WAIT_TIMEOUT);
  return 0;
}

// Returns once listening, or false.
static bool listen_rpc(void) {
  DWORD session;
  if (ProcessIdToSessionId(GetCurrentProcessId(), &session)) g_session = session;
  use_endpoint(NULL);
  note_desktop(L"Default", 0);
  note_desktop(L"root", 0);
  RPC_IF_HANDLE specs[] = {NvdaController_v1_0_s_ifspec, NvdaController2_v1_0_s_ifspec,
                           NvdaController3_v1_0_s_ifspec};
  for (unsigned i = 0; i < sizeof specs / sizeof specs[0]; ++i)
    if (RpcServerRegisterIf(specs[i], NULL, NULL) != RPC_S_OK) return false;
  RPC_STATUS st = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
  if (st != RPC_S_OK && st != RPC_S_ALREADY_LISTENING) return false;
  HANDLE t = CreateThread(NULL, 0, watch_desktops, NULL, 0, NULL);
  if (t != NULL) CloseHandle(t);
  return true;
}

// --- The service --------------------------------------------------------------------------------------------

static void report(DWORD state, DWORD exit_code) {
  SERVICE_STATUS s = {0};
  s.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  s.dwCurrentState = state;
  s.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
  s.dwWin32ExitCode = exit_code;
  SetServiceStatus(g_status_handle, &s);
}

static DWORD WINAPI control(DWORD code, DWORD type, void *data, void *context) {
  (void)type, (void)data, (void)context;
  if (code == SERVICE_CONTROL_STOP || code == SERVICE_CONTROL_SHUTDOWN) {
    report(SERVICE_STOP_PENDING, 0);
    SetEvent(g_stop_event);
    return NO_ERROR;
  }
  return code == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI service_main(DWORD argc, wchar_t **argv) {
  (void)argc, (void)argv;
  g_status_handle = RegisterServiceCtrlHandlerExW(SERVICE_NAME, control, NULL);
  if (g_status_handle == NULL) return;
  report(SERVICE_RUNNING, 0);  // already listening: see main
  WaitForSingleObject(g_stop_event, INFINITE);
  RpcMgmtStopServerListening(NULL);
  report(SERVICE_STOPPED, 0);
}

// --- Installing ---------------------------------------------------------------------------------------------

static int install(void) {
  wchar_t path[MAX_PATH + 2] = L"\"";
  DWORD n = GetModuleFileNameW(NULL, path + 1, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return 1;
  path[n + 1] = L'"';
  path[n + 2] = 0;
  SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
  if (scm == NULL) {
    printf("sommelier_nvda: no service manager (error %lu)\n", GetLastError());
    return 1;
  }
  // An older copy just removed is only marked for deletion until its process has exited.
  SC_HANDLE svc = NULL;
  for (int i = 0; i < 100; ++i) {
    svc = CreateServiceW(scm, SERVICE_NAME, L"Sommelier NVDA controller", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                         SERVICE_AUTO_START, SERVICE_ERROR_IGNORE, path, NULL, NULL, NULL, NULL, NULL);
    if (svc != NULL || GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE) break;
    Sleep(100);
  }
  if (svc == NULL && GetLastError() == ERROR_SERVICE_EXISTS) {
    svc = OpenServiceW(scm, SERVICE_NAME, SERVICE_ALL_ACCESS);
    if (svc != NULL)
      ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_IGNORE, path, NULL,
                           NULL, NULL, NULL, NULL, L"Sommelier NVDA controller");
  }
  if (svc == NULL) {
    printf("sommelier_nvda: cannot create the service (error %lu)\n", GetLastError());
    CloseServiceHandle(scm);
    return 1;
  }
  SERVICE_DESCRIPTIONW description = {
      L"Answers NVDA's controller interface for programs in this bottle and speaks through Sommelier."};
  ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &description);
  // While a prefix is starting, the service manager holds its database for the auto-start services and refuses
  // to start another (ERROR_SERVICE_DATABASE_LOCKED) for a moment.
  int rc = 1;
  for (int i = 0; i < 50 && rc != 0; ++i) {
    if (StartServiceW(svc, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) rc = 0;
    else if (GetLastError() == ERROR_SERVICE_DATABASE_LOCKED) Sleep(200);
    else break;
  }
  if (rc != 0) printf("sommelier_nvda: the service did not start (error %lu)\n", GetLastError());
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return rc;
}

static int uninstall(void) {
  SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
  if (scm == NULL) return 1;
  SC_HANDLE svc = OpenServiceW(scm, SERVICE_NAME, SERVICE_ALL_ACCESS);
  if (svc == NULL) {
    DWORD err = GetLastError();  // before CloseServiceHandle, which can change it
    CloseServiceHandle(scm);
    return err == ERROR_SERVICE_DOES_NOT_EXIST ? 0 : 1;
  }
  SERVICE_STATUS status;
  if (ControlService(svc, SERVICE_CONTROL_STOP, &status)) {
    for (int i = 0; i < 100 && QueryServiceStatus(svc, &status) && status.dwCurrentState != SERVICE_STOPPED; ++i)
      Sleep(50);
  }
  int rc = DeleteService(svc) ? 0 : 1;
  if (rc != 0) printf("sommelier_nvda: cannot delete the service (error %lu)\n", GetLastError());
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return rc;
}

int wmain(int argc, wchar_t **argv) {
  sml_attach();
  if (argc > 1 && lstrcmpW(argv[1], L"--install") == 0) return install();
  if (argc > 1 && lstrcmpW(argv[1], L"--remove") == 0) return uninstall();
  bool console = argc > 1 && lstrcmpW(argv[1], L"--console") == 0;
  if (argc > 1 && !console) {
    printf("usage: sommelier_nvda [--install | --remove | --console]\n");
    return 2;
  }
  g_stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
  // Listening first, so the endpoint is there by the time the service manager hears the service is up, and Wine
  // starts the first program of the prefix only after that.
  if (g_stop_event == NULL || !listen_rpc()) {
    printf("sommelier_nvda: cannot listen at NVDA's endpoints\n");
    return 1;
  }
  if (console) {
    printf("listening; Ctrl+C to stop\n");
    fflush(stdout);
    WaitForSingleObject(g_stop_event, INFINITE);
    return 0;
  }
  SERVICE_TABLE_ENTRYW table[] = {{(wchar_t *)SERVICE_NAME, service_main}, {NULL, NULL}};
  if (!StartServiceCtrlDispatcherW(table)) {
    printf("sommelier_nvda: not started as a service (use --install, or --console)\n");
    return 1;
  }
  return 0;
}
