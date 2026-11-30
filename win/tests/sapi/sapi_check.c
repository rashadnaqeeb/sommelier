/* Drive SAPI from C through ISpVoice: list the voices, speak to the speakers (sync, async, purge, rate,
   volume, SAPI XML), render to streams, and take events (a Win32 event, and _ISpeechVoiceEvents sinks in
   both apartments, also after unused DLLs were freed). Prints ok or FAIL with the HRESULT for each.
   Usage: sapi_check.exe [part of the voice's token id: Sommelier for Sommelier's SAPI, SpikeTone (the
   default) for the tone voice]. Results: CLAUDE.md, SAPI. */
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <initguid.h>
#include <sapi.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>

DEFINE_GUID(SPDFID_WaveFormatEx_, 0xc31adbae, 0x527f, 0x4ff5, 0xa2, 0x30, 0xf6, 0x2b, 0xb6, 0x1f, 0xf7, 0x0c);

#define CHECK(label, expr) do { HRESULT hr_ = (expr); printf("%-44s %s (%#lx)\n", label, SUCCEEDED(hr_) ? "ok" : "FAIL", hr_); } while (0)

static ISpObjectToken *find_voice(const WCHAR *want)
{
  ISpObjectTokenCategory *cat = NULL;
  IEnumSpObjectTokens *en = NULL;
  ISpObjectToken *found = NULL;
  ULONG n = 0;
  HRESULT hr = CoCreateInstance(&CLSID_SpObjectTokenCategory, NULL, CLSCTX_ALL, &IID_ISpObjectTokenCategory,
                                (void **)&cat);
  if (FAILED(hr)) { printf("token category: %#lx\n", hr); return NULL; }
  ISpObjectTokenCategory_SetId(cat, SPCAT_VOICES, FALSE);
  WCHAR *def = NULL;
  hr = ISpObjectTokenCategory_GetDefaultTokenId(cat, &def);
  printf("default voice: %ls (%#lx)\n", def ? def : L"-", hr);
  CoTaskMemFree(def);
  hr = ISpObjectTokenCategory_EnumTokens(cat, NULL, NULL, &en);
  if (SUCCEEDED(hr)) IEnumSpObjectTokens_GetCount(en, &n);
  printf("voices: %lu (%#lx)\n", n, hr);
  for (ULONG i = 0; i < n; i++) {
    ISpObjectToken *t = NULL;
    WCHAR *id = NULL, *name = NULL;
    if (FAILED(IEnumSpObjectTokens_Item(en, i, &t))) continue;
    ISpObjectToken_GetId(t, &id);
    ISpObjectToken_GetStringValue(t, NULL, &name);
    printf("  %ls: %ls\n", name ? name : L"-", id ? id : L"-");
    if (!found && id && wcsstr(id, want)) { found = t; ISpObjectToken_AddRef(t); }
    CoTaskMemFree(id);
    CoTaskMemFree(name);
    ISpObjectToken_Release(t);
  }
  if (en) IEnumSpObjectTokens_Release(en);
  ISpObjectTokenCategory_Release(cat);
  return found;
}

static double now_ms(void)
{
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return c.QuadPart * 1000.0 / f.QuadPart;
}

static void to_stream(ISpVoice *v, const char *what, REFCLSID clsid)
{
  ISpStream *sps = NULL;
  IStream *mem = NULL;
  WAVEFORMATEX w = { WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0 };
  HRESULT hr;
  printf("--- render to %s\n", what);
  if (clsid) {
    hr = CoCreateInstance(clsid, NULL, CLSCTX_ALL, &IID_ISpStream, (void **)&sps);
    CHECK("  create stream class", hr);
    if (FAILED(hr)) return;
  } else {
    CHECK("  create SpStream", hr = CoCreateInstance(&CLSID_SpStream, NULL, CLSCTX_ALL, &IID_ISpStream, (void **)&sps));
    if (FAILED(hr)) return;
    CreateStreamOnHGlobal(NULL, TRUE, &mem);
    CHECK("  SetBaseStream(HGLOBAL, 16 kHz)", ISpStream_SetBaseStream(sps, mem, &SPDFID_WaveFormatEx_, &w));
  }
  if (clsid && IsEqualCLSID(clsid, &CLSID_SpFileStream))
    CHECK("  BindToFile", ISpStream_BindToFile(sps, L"C:\\spike_out.wav", SPFM_CREATE_ALWAYS, &SPDFID_WaveFormatEx_, &w, 0));
  CHECK("  SetOutput(stream)", ISpVoice_SetOutput(v, (IUnknown *)sps, TRUE));
  double t = now_ms();
  CHECK("  Speak sync (10 chars)", ISpVoice_Speak(v, L"render one", 0, NULL));
  printf("  took %.0f ms\n", now_ms() - t);
  {
    STATSTG st;
    IStream *s = mem;
    if (!s) ISpStream_QueryInterface(sps, &IID_IStream, (void **)&s); else IStream_AddRef(s);
    if (s && SUCCEEDED(IStream_Stat(s, &st, STATFLAG_NONAME)))
      printf("  stream holds %llu bytes%s\n", st.cbSize.QuadPart, st.cbSize.QuadPart ? "" : " (FAIL: nothing rendered)");
    if (s) IStream_Release(s);
  }
  if (clsid && IsEqualCLSID(clsid, &CLSID_SpFileStream)) ISpStream_Close(sps);
  ISpVoice_SetOutput(v, NULL, TRUE);
  ISpStream_Release(sps);
  if (mem) IStream_Release(mem);
}

/* A minimal _ISpeechVoiceEvents sink: counts StartStream (DISPID 1) and EndStream (DISPID 2). */
static const GUID DIID_VoiceEvents = {0xa372acd1, 0x3bef, 0x4bbd, {0x8f, 0xfb, 0xcb, 0x3e, 0x2b, 0x41, 0x6a, 0xf8}};
typedef struct { IDispatch iface; LONG ref; volatile LONG starts, ends; DWORD thread; volatile LONG wrong_thread; } Sink;
static HRESULT WINAPI sk_qi(IDispatch *d, REFIID r, void **o) {
  if (IsEqualIID(r, &IID_IUnknown) || IsEqualIID(r, &IID_IDispatch) || IsEqualIID(r, &DIID_VoiceEvents)) {
    *o = d; IDispatch_AddRef(d); return S_OK;
  }
  *o = NULL; return E_NOINTERFACE;
}
static ULONG WINAPI sk_addref(IDispatch *d) { return InterlockedIncrement(&((Sink *)d)->ref); }
static ULONG WINAPI sk_release(IDispatch *d) { return InterlockedDecrement(&((Sink *)d)->ref); }
static HRESULT WINAPI sk_count(IDispatch *d, UINT *n) { (void)d; *n = 0; return S_OK; }
static HRESULT WINAPI sk_ti(IDispatch *d, UINT i, LCID l, ITypeInfo **t) { (void)d; (void)i; (void)l; *t = NULL; return E_NOTIMPL; }
static HRESULT WINAPI sk_ids(IDispatch *d, REFIID r, LPOLESTR *n, UINT c, LCID l, DISPID *id) {
  (void)d; (void)r; (void)n; (void)c; (void)l; (void)id; return E_NOTIMPL;
}
static HRESULT WINAPI sk_invoke(IDispatch *d, DISPID id, REFIID r, LCID l, WORD f, DISPPARAMS *p, VARIANT *res,
                                EXCEPINFO *e, UINT *a) {
  Sink *s = (Sink *)d;
  (void)r; (void)l; (void)f; (void)res; (void)e; (void)a;
  if (GetCurrentThreadId() != s->thread) InterlockedIncrement(&s->wrong_thread);
  if (p->cArgs == 2 && V_VT(&p->rgvarg[1]) == VT_I4) {
    if (id == 1) InterlockedIncrement(&s->starts);
    if (id == 2) InterlockedIncrement(&s->ends);
  }
  return S_OK;
}
static IDispatchVtbl sk_vtbl = {sk_qi, sk_addref, sk_release, sk_count, sk_ti, sk_ids, sk_invoke};

/* Connect a sink, speak twice asynchronously, and read messages until both lines end (or 10 s). In a
   single-threaded apartment the events must arrive on this thread, through its messages. */
static void events_check(const char *label, ISpVoice *v) {
  Sink sink = {{&sk_vtbl}, 1, 0, 0, GetCurrentThreadId(), 0};
  IConnectionPointContainer *cpc = NULL;
  IConnectionPoint *cp = NULL;
  DWORD cookie = 0;
  HRESULT hr = ISpVoice_QueryInterface(v, &IID_IConnectionPointContainer, (void **)&cpc);
  if (SUCCEEDED(hr)) hr = IConnectionPointContainer_FindConnectionPoint(cpc, &DIID_VoiceEvents, &cp);
  if (SUCCEEDED(hr)) hr = IConnectionPoint_Advise(cp, (IUnknown *)&sink.iface, &cookie);
  if (FAILED(hr)) {
    printf("%-44s FAIL (connect %#lx)\n", label, hr);
  } else {
    ISpVoice_Speak(v, L"events one", SPF_ASYNC, NULL);
    ISpVoice_Speak(v, L"events two", SPF_ASYNC, NULL);
    double t = now_ms();
    while (sink.ends < 2 && now_ms() - t < 10000) {
      MSG m;
      while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
      MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
    }
    bool ok = sink.starts == 2 && sink.ends == 2 && (sink.wrong_thread == 0 || strstr(label, "multi"));
    printf("%-44s %s (start x%ld, end x%ld%s)\n", label, ok ? "ok" : "FAIL", sink.starts, sink.ends,
           sink.wrong_thread && !strstr(label, "multi") ? ", on the wrong thread" : "");
    IConnectionPoint_Unadvise(cp, cookie);
  }
  if (cp) IConnectionPoint_Release(cp);
  if (cpc) IConnectionPointContainer_Release(cpc);
}

static DWORD WINAPI sta_thread(void *param) {
  (void)param;
  CoInitialize(NULL);
  ISpVoice *v = NULL;
  if (SUCCEEDED(CoCreateInstance(&CLSID_SpVoice, NULL, CLSCTX_ALL, &IID_ISpVoice, (void **)&v))) {
    events_check("_ISpeechVoiceEvents, single-threaded apartment", v);
    ISpVoice_Release(v);
  }
  /* With no object left the DLL may be unloaded; a voice made after that must still get its events. */
  CoFreeUnusedLibrariesEx(0, 0);
  if (SUCCEEDED(CoCreateInstance(&CLSID_SpVoice, NULL, CLSCTX_ALL, &IID_ISpVoice, (void **)&v))) {
    events_check("events again, after freeing unused DLLs", v);
    ISpVoice_Release(v);
  }
  CoUninitialize();
  return 0;
}

int wmain(int argc, WCHAR **argv)
{
  CoInitializeEx(NULL, COINIT_MULTITHREADED);
  ISpVoice *v = NULL;
  HRESULT hr;
  ISpObjectToken *tone = find_voice(argc > 1 ? argv[1] : L"SpikeTone");
  CHECK("CoCreateInstance SpVoice", hr = CoCreateInstance(&CLSID_SpVoice, NULL, CLSCTX_ALL, &IID_ISpVoice, (void **)&v));
  if (FAILED(hr)) return 1;
  ISpObjectToken *cur = NULL;
  WCHAR *id = NULL;
  CHECK("GetVoice", ISpVoice_GetVoice(v, &cur));
  if (cur) { ISpObjectToken_GetId(cur, &id); printf("  current voice %ls\n", id ? id : L"-"); CoTaskMemFree(id); ISpObjectToken_Release(cur); }
  if (tone) CHECK("SetVoice(the voice asked for)", ISpVoice_SetVoice(v, tone));

  double t = now_ms();
  CHECK("Speak sync to speakers (25 chars, ~1 s)", ISpVoice_Speak(v, L"speakers, synchronous one", 0, NULL));
  printf("  took %.0f ms\n", now_ms() - t);

  t = now_ms();
  CHECK("Speak async", ISpVoice_Speak(v, L"speakers, asynchronous", SPF_ASYNC, NULL));
  printf("  returned after %.0f ms\n", now_ms() - t);
  CHECK("WaitUntilDone", ISpVoice_WaitUntilDone(v, 5000));
  printf("  done after %.0f ms\n", now_ms() - t);

  CHECK("Speak async long (4 s)", ISpVoice_Speak(v, L"a long line that should be cut off by the purge that follows it soon after", SPF_ASYNC, NULL));
  Sleep(500);
  t = now_ms();
  CHECK("Speak(NULL, PURGE)", ISpVoice_Speak(v, NULL, SPF_PURGEBEFORESPEAK, NULL));
  CHECK("WaitUntilDone after purge", ISpVoice_WaitUntilDone(v, 5000));
  printf("  stopped after %.0f ms\n", now_ms() - t);

  SPVOICESTATUS st;
  CHECK("GetStatus", ISpVoice_GetStatus(v, &st, NULL));

  CHECK("SetRate(10)", ISpVoice_SetRate(v, 10));
  CHECK("SetVolume(50)", ISpVoice_SetVolume(v, 50));
  t = now_ms();
  CHECK("Speak at rate 10 volume 50 (~0.33 s)", ISpVoice_Speak(v, L"fast and quiet one", 0, NULL));
  printf("  took %.0f ms\n", now_ms() - t);
  ISpVoice_SetRate(v, 0);
  ISpVoice_SetVolume(v, 100);

  CHECK("Speak XML", ISpVoice_Speak(v, L"<rate absspeed=\"5\">xml rate</rate> <volume level=\"30\">quiet</volume>", 0, NULL));

  to_stream(v, "SpStream over an HGLOBAL IStream", NULL);
  to_stream(v, "SpMemoryStream", &CLSID_SpMemoryStream);
  to_stream(v, "SpFileStream", &CLSID_SpFileStream);

  /* Events, used by games to know when a line has finished. */
  CHECK("SetNotifyWin32Event", ISpVoice_SetNotifyWin32Event(v));
  CHECK("SetInterest(END_INPUT_STREAM)", ISpVoice_SetInterest(v, SPFEI(SPEI_END_INPUT_STREAM), SPFEI(SPEI_END_INPUT_STREAM)));
  {
    ULONG n = 0;
    SPEVENT ev;
    int ends = 0;
    ISpVoice_Speak(v, L"event", SPF_ASYNC, &n);
    t = now_ms();
    while (ends == 0 && now_ms() - t < 5000 && ISpVoice_WaitForNotifyEvent(v, 5000) == S_OK)
      while (ISpVoice_GetEvents(v, 1, &ev, NULL) == S_OK)
        if (ev.eEventId == SPEI_END_INPUT_STREAM && ev.ulStreamNum == n) ends++;
    printf("%-44s %s\n", "END_INPUT_STREAM through the Win32 event", ends == 1 ? "ok" : "FAIL");
  }
  events_check("_ISpeechVoiceEvents, multithreaded apartment", v);
  {
    HANDLE th = CreateThread(NULL, 0, sta_thread, NULL, 0, NULL);
    WaitForSingleObject(th, 20000);
    CloseHandle(th);
  }

  if (tone) ISpObjectToken_Release(tone);
  ISpVoice_Release(v);
  CoUninitialize();
  printf("end\n");
  return 0;
}
