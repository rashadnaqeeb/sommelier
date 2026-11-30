/* A test SAPI 5 voice engine (ISpTTSEngine, ISpObjectWithToken) that "speaks" a 440 Hz tone, 40 ms per
   character (at most 4 s), scaled by rate and volume. Logs every call to C:\sapi_spike.log. Register it with
   register_tone.sh. Used to see what Wine's SAPI and System.Speech do with an
   engine; not part of Sommelier. */
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <initguid.h>
#include <sapi.h>
#include <stdio.h>
#include <math.h>
#include <stddef.h>

DEFINE_GUID(CLSID_SpikeTone, 0x30df3551, 0x2aa3, 0x40f6, 0x91, 0xd1, 0x8f, 0x40, 0xe5, 0x67, 0xe3, 0x1f);
DEFINE_GUID(IID_ISpTTSEngine_, 0xa74d7c8e, 0x4cc5, 0x4f2f, 0xa6, 0xeb, 0x80, 0x4d, 0xee, 0x18, 0x50, 0x0e);
DEFINE_GUID(SPDFID_WaveFormatEx_, 0xc31adbae, 0x527f, 0x4ff5, 0xa2, 0x30, 0xf6, 0x2b, 0xb6, 0x1f, 0xf7, 0x0c);

typedef struct SPVTEXTFRAG_ {
  struct SPVTEXTFRAG_ *pNext;
  SPVSTATE State;
  LPCWSTR pTextStart;
  ULONG ulTextLen;
  ULONG ulTextSrcOffset;
} SPVTEXTFRAG_;

typedef struct Site Site;
typedef struct {
  HRESULT (STDMETHODCALLTYPE *QueryInterface)(Site *, REFIID, void **);
  ULONG (STDMETHODCALLTYPE *AddRef)(Site *);
  ULONG (STDMETHODCALLTYPE *Release)(Site *);
  HRESULT (STDMETHODCALLTYPE *AddEvents)(Site *, const SPEVENT *, ULONG);
  HRESULT (STDMETHODCALLTYPE *GetEventInterest)(Site *, ULONGLONG *);
  DWORD (STDMETHODCALLTYPE *GetActions)(Site *);
  HRESULT (STDMETHODCALLTYPE *Write)(Site *, const void *, ULONG, ULONG *);
  HRESULT (STDMETHODCALLTYPE *GetRate)(Site *, LONG *);
  HRESULT (STDMETHODCALLTYPE *GetVolume)(Site *, USHORT *);
  HRESULT (STDMETHODCALLTYPE *GetSkipInfo)(Site *, int *, LONG *);
  HRESULT (STDMETHODCALLTYPE *CompleteSkip)(Site *, LONG);
} SiteVtbl;
struct Site { const SiteVtbl *v; };

static LONG g_locks;

static void logf_(const char *fmt, ...)
{
  char buf[2048], exe[MAX_PATH];
  va_list ap;
  SYSTEMTIME t;
  GetLocalTime(&t);
  GetModuleFileNameA(NULL, exe, sizeof exe);
  const char *base = strrchr(exe, '\\');
  int n = snprintf(buf, sizeof buf, "%02d:%02d:%02d.%03d %s(%d-bit) t%lu ", t.wHour, t.wMinute, t.wSecond,
                   t.wMilliseconds, base ? base + 1 : exe, (int)sizeof(void *) * 8, GetCurrentThreadId());
  va_start(ap, fmt);
  n += vsnprintf(buf + n, sizeof buf - n, fmt, ap);
  va_end(ap);
  if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
  buf[n++] = '\n';
  HANDLE h = CreateFileA("C:\\sapi_spike.log", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_ALWAYS, 0, NULL);
  if (h != INVALID_HANDLE_VALUE) {
    DWORD w;
    WriteFile(h, buf, n, &w, NULL);
    CloseHandle(h);
  }
}

static void guid_str(const GUID *g, char *out)
{
  if (!g) { strcpy(out, "(null)"); return; }
  sprintf(out, "%08lx-%04x-%04x", (unsigned long)g->Data1, g->Data2, g->Data3);
}

typedef struct {
  ISpObjectWithToken tok;           /* first, so the object pointer is also an ISpObjectWithToken */
  struct { const void *v; } eng;    /* ISpTTSEngine */
  LONG ref;
  ISpObjectToken *token;
} Engine;

#define FROM_ENG(p) ((Engine *)((char *)(p) - offsetof(Engine, eng)))

static HRESULT qi(Engine *e, REFIID riid, void **out)
{
  char g[64];
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ISpTTSEngine_)) *out = &e->eng;
  else if (IsEqualIID(riid, &IID_ISpObjectWithToken)) *out = &e->tok;
  else {
    guid_str(riid, g);
    logf_("engine QI %s: no", g);
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&e->ref);
  return S_OK;
}

static ULONG release(Engine *e)
{
  LONG r = InterlockedDecrement(&e->ref);
  if (!r) {
    logf_("engine destroyed");
    if (e->token) ISpObjectToken_Release(e->token);
    HeapFree(GetProcessHeap(), 0, e);
    InterlockedDecrement(&g_locks);
  }
  return r;
}

/* ISpObjectWithToken */
static HRESULT STDMETHODCALLTYPE tok_qi(ISpObjectWithToken *t, REFIID r, void **o) { return qi((Engine *)t, r, o); }
static ULONG STDMETHODCALLTYPE tok_addref(ISpObjectWithToken *t) { return InterlockedIncrement(&((Engine *)t)->ref); }
static ULONG STDMETHODCALLTYPE tok_release(ISpObjectWithToken *t) { return release((Engine *)t); }
static HRESULT STDMETHODCALLTYPE tok_set(ISpObjectWithToken *t, ISpObjectToken *token)
{
  Engine *e = (Engine *)t;
  WCHAR *id = NULL;
  if (token) ISpObjectToken_GetId(token, &id);
  logf_("SetObjectToken %ls", id ? id : L"(null)");
  CoTaskMemFree(id);
  if (token) ISpObjectToken_AddRef(token);
  if (e->token) ISpObjectToken_Release(e->token);
  e->token = token;
  return S_OK;
}
static HRESULT STDMETHODCALLTYPE tok_get(ISpObjectWithToken *t, ISpObjectToken **token)
{
  Engine *e = (Engine *)t;
  *token = e->token;
  if (e->token) ISpObjectToken_AddRef(e->token);
  return e->token ? S_OK : S_FALSE;
}
static const ISpObjectWithTokenVtbl tok_vtbl = { tok_qi, tok_addref, tok_release, tok_set, tok_get };

/* ISpTTSEngine */
static HRESULT STDMETHODCALLTYPE eng_qi(void *t, REFIID r, void **o) { return qi(FROM_ENG(t), r, o); }
static ULONG STDMETHODCALLTYPE eng_addref(void *t) { return InterlockedIncrement(&FROM_ENG(t)->ref); }
static ULONG STDMETHODCALLTYPE eng_release(void *t) { return release(FROM_ENG(t)); }

#define RATE 22050

static HRESULT STDMETHODCALLTYPE eng_speak(void *t, DWORD flags, REFGUID fmt, const WAVEFORMATEX *wfx,
                                           const SPVTEXTFRAG_ *frags, Site *site)
{
  (void)t;
  char g[64];
  guid_str(fmt, g);
  LONG rate = 0;
  USHORT vol = 100;
  site->v->GetRate(site, &rate);
  site->v->GetVolume(site, &vol);
  logf_("Speak flags=%#lx fmt=%s wfx=%lu/%u/%u site rate=%ld volume=%u", flags, g,
        wfx ? wfx->nSamplesPerSec : 0, wfx ? wfx->wBitsPerSample : 0, wfx ? wfx->nChannels : 0, rate, vol);
  /* Is there any way to tell a speaker from a stream? Try a few interfaces on the site. */
  static const GUID *probes[] = { &IID_ISpStreamFormat, &IID_ISpAudio, &IID_IStream, &IID_ISpEventSink };
  for (unsigned i = 0; i < sizeof probes / sizeof *probes; i++) {
    void *p = NULL;
    HRESULT hr = site->v->QueryInterface(site, probes[i], &p);
    guid_str(probes[i], g);
    logf_("  site QI %s -> %#lx", g, hr);
    if (SUCCEEDED(hr)) ((IUnknown *)p)->lpVtbl->Release(p);
  }

  ULONG chars = 0;
  for (const SPVTEXTFRAG_ *f = frags; f; f = f->pNext) {
    logf_("  frag action=%d rateadj=%ld volume=%lu silence=%lu text=\"%.*ls\"", f->State.eAction, f->State.RateAdj,
          f->State.Volume, f->State.SilenceMSecs, (int)f->ulTextLen, f->pTextStart);
    if (f->State.eAction == SPVA_Speak || f->State.eAction == SPVA_SpellOut) chars += f->ulTextLen;
  }

  double total_ms = chars * 40.0;
  if (total_ms > 4000) total_ms = 4000;
  double played_ms = 0, phase = 0;
  short buf[RATE / 50]; /* 20 ms */
  ULONG written = 0;
  DWORD start = GetTickCount();
  while (played_ms < total_ms * pow(3.0, -rate / 10.0)) {
    DWORD act = site->v->GetActions(site);
    if (act & 1) { /* SPVES_ABORT */
      logf_("  abort after %lu bytes, %lu ms", written, GetTickCount() - start);
      return S_OK;
    }
    if (act & 4) { site->v->GetRate(site, &rate); logf_("  rate now %ld", rate); }
    if (act & 8) { site->v->GetVolume(site, &vol); logf_("  volume now %u", vol); }
    for (unsigned i = 0; i < sizeof buf / sizeof *buf; i++) {
      buf[i] = (short)(sin(phase) * 8000 * vol / 100);
      phase += 2 * 3.14159265358979 * 440 / RATE;
    }
    ULONG w = 0;
    HRESULT hr = site->v->Write(site, buf, sizeof buf, &w);
    if (FAILED(hr)) {
      logf_("  Write failed %#lx", hr);
      return hr;
    }
    written += w;
    played_ms += 20;
  }
  logf_("  done: %lu bytes written in %lu ms", written, GetTickCount() - start);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE eng_format(void *t, const GUID *target_fmt, const WAVEFORMATEX *target,
                                            GUID *out_fmt, WAVEFORMATEX **out)
{
  (void)t;
  char g[64];
  guid_str(target_fmt, g);
  logf_("GetOutputFormat target=%s %lu/%u/%u", g, target ? target->nSamplesPerSec : 0,
        target ? target->wBitsPerSample : 0, target ? target->nChannels : 0);
  WAVEFORMATEX *w = CoTaskMemAlloc(sizeof *w);
  if (!w) return E_OUTOFMEMORY;
  w->wFormatTag = WAVE_FORMAT_PCM;
  w->nChannels = 1;
  w->nSamplesPerSec = RATE;
  w->wBitsPerSample = 16;
  w->nBlockAlign = 2;
  w->nAvgBytesPerSec = RATE * 2;
  w->cbSize = 0;
  *out_fmt = SPDFID_WaveFormatEx_;
  *out = w;
  return S_OK;
}

static const struct {
  void *qi, *addref, *release, *speak, *format;
} eng_vtbl = { eng_qi, eng_addref, eng_release, eng_speak, eng_format };

/* Class factory */
static HRESULT STDMETHODCALLTYPE cf_qi(IClassFactory *cf, REFIID r, void **o)
{
  if (IsEqualIID(r, &IID_IUnknown) || IsEqualIID(r, &IID_IClassFactory)) { *o = cf; return S_OK; }
  *o = NULL;
  return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE cf_addref(IClassFactory *cf) { (void)cf; return 2; }
static ULONG STDMETHODCALLTYPE cf_release(IClassFactory *cf) { (void)cf; return 1; }
static HRESULT STDMETHODCALLTYPE cf_create(IClassFactory *cf, IUnknown *outer, REFIID r, void **o)
{
  (void)cf;
  *o = NULL;
  if (outer) return CLASS_E_NOAGGREGATION;
  Engine *e = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *e);
  if (!e) return E_OUTOFMEMORY;
  e->tok.lpVtbl = (ISpObjectWithTokenVtbl *)&tok_vtbl;
  e->eng.v = &eng_vtbl;
  e->ref = 1;
  InterlockedIncrement(&g_locks);
  logf_("engine created");
  HRESULT hr = qi(e, r, o);
  release(e);
  return hr;
}
static HRESULT STDMETHODCALLTYPE cf_lock(IClassFactory *cf, BOOL lock)
{
  (void)cf;
  if (lock) InterlockedIncrement(&g_locks); else InterlockedDecrement(&g_locks);
  return S_OK;
}
static const IClassFactoryVtbl cf_vtbl = { cf_qi, cf_addref, cf_release, cf_create, cf_lock };
static IClassFactory g_cf = { (IClassFactoryVtbl *)&cf_vtbl };

__declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID c, REFIID r, void **o)
{
  if (!IsEqualCLSID(c, &CLSID_SpikeTone)) return CLASS_E_CLASSNOTAVAILABLE;
  return cf_qi(&g_cf, r, o);
}

__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void) { return g_locks ? S_FALSE : S_OK; }
