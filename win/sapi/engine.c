// The voices' engine (ISpTTSEngine, ISpObjectWithToken), for System.Speech, which hosts engines itself with its own
// audio output and never uses SpVoice (CLAUDE.md, SAPI). Every voice token Sommelier registers names it.
//
// Speakers or stream: System.Speech asks for the engine's format with no target when it speaks to the speakers,
// and with the stream's format otherwise. To the speakers, the text goes to the helper (the screen reader, or the
// system voice) and Speak returns once it has been said; nothing is written. To a stream, the helper renders it in
// the stream's format. Under Wine's own SpVoice, which always names a target, every line is rendered and Wine plays
// it: the system voice, not the screen reader, but speech.
#include "sapi_private.h"

// sapiddk.h is not in mingw-w64: the engine site and text fragments as SAPI 5.4 defines them.
typedef struct SPVTEXTFRAG_ {
  struct SPVTEXTFRAG_ *pNext;
  SPVSTATE State;
  LPCWSTR pTextStart;
  ULONG ulTextLen;
  ULONG ulTextSrcOffset;
} SPVTEXTFRAG_;

typedef struct Site Site;
typedef struct {
  HRESULT(STDMETHODCALLTYPE *QueryInterface)(Site *, REFIID, void **);
  ULONG(STDMETHODCALLTYPE *AddRef)(Site *);
  ULONG(STDMETHODCALLTYPE *Release)(Site *);
  HRESULT(STDMETHODCALLTYPE *AddEvents)(Site *, const SPEVENT *, ULONG);
  HRESULT(STDMETHODCALLTYPE *GetEventInterest)(Site *, ULONGLONG *);
  DWORD(STDMETHODCALLTYPE *GetActions)(Site *);
  HRESULT(STDMETHODCALLTYPE *Write)(Site *, const void *, ULONG, ULONG *);
  HRESULT(STDMETHODCALLTYPE *GetRate)(Site *, LONG *);
  HRESULT(STDMETHODCALLTYPE *GetVolume)(Site *, USHORT *);
  HRESULT(STDMETHODCALLTYPE *GetSkipInfo)(Site *, int *, LONG *);
  HRESULT(STDMETHODCALLTYPE *CompleteSkip)(Site *, LONG);
} SiteVtbl;
struct Site {
  const SiteVtbl *v;
};

#define SPVES_ABORT_ 1

typedef struct Engine Engine;
typedef struct {
  HRESULT(STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
  ULONG(STDMETHODCALLTYPE *AddRef)(void *);
  ULONG(STDMETHODCALLTYPE *Release)(void *);
  HRESULT(STDMETHODCALLTYPE *Speak)(void *, DWORD, REFGUID, const WAVEFORMATEX *, const SPVTEXTFRAG_ *, Site *);
  HRESULT(STDMETHODCALLTYPE *GetOutputFormat)(void *, const GUID *, const WAVEFORMATEX *, GUID *, WAVEFORMATEX **);
} EngineVtbl;

struct Engine {
  ISpObjectWithToken ISpObjectWithToken_iface;
  struct {
    const EngineVtbl *lpVtbl;
  } ISpTTSEngine_iface;
  LONG ref;
  CRITICAL_SECTION cs;
  ISpObjectToken *token;
  WCHAR *voice;            // the name rendered with; empty for the Spoken Content voice
  volatile bool speakers;  // the last format asked for had no target
};

static Engine *from_tok(ISpObjectWithToken *iface) { return (Engine *)iface; }
static Engine *from_eng(void *iface) { return CONTAINING_RECORD(iface, Engine, ISpTTSEngine_iface); }

static HRESULT engine_qi(Engine *e, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ISpTTSEngine_))
    *out = &e->ISpTTSEngine_iface;
  else if (IsEqualIID(riid, &IID_ISpObjectWithToken))
    *out = &e->ISpObjectWithToken_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&e->ref);
  return S_OK;
}

static ULONG engine_release(Engine *e) {
  LONG r = InterlockedDecrement(&e->ref);
  if (!r) {
    if (e->token) ISpObjectToken_Release(e->token);
    mem_free(e->voice);
    DeleteCriticalSection(&e->cs);
    mem_free(e);
    module_unlock();
  }
  return r;
}

static HRESULT WINAPI tok_QueryInterface(ISpObjectWithToken *iface, REFIID riid, void **out) {
  return engine_qi(from_tok(iface), riid, out);
}
static ULONG WINAPI tok_AddRef(ISpObjectWithToken *iface) { return InterlockedIncrement(&from_tok(iface)->ref); }
static ULONG WINAPI tok_Release(ISpObjectWithToken *iface) { return engine_release(from_tok(iface)); }
static HRESULT WINAPI tok_SetObjectToken(ISpObjectWithToken *iface, ISpObjectToken *token) {
  Engine *e = from_tok(iface);
  WCHAR *voice = voice_name_for(token);
  EnterCriticalSection(&e->cs);
  if (token) ISpObjectToken_AddRef(token);
  if (e->token) ISpObjectToken_Release(e->token);
  e->token = token;
  mem_free(e->voice);
  e->voice = voice;
  LeaveCriticalSection(&e->cs);
  return S_OK;
}
static HRESULT WINAPI tok_GetObjectToken(ISpObjectWithToken *iface, ISpObjectToken **token) {
  Engine *e = from_tok(iface);
  if (!token) return E_POINTER;
  EnterCriticalSection(&e->cs);
  *token = e->token;
  if (*token) ISpObjectToken_AddRef(*token);
  LeaveCriticalSection(&e->cs);
  return *token ? S_OK : S_FALSE;
}
static const ISpObjectWithTokenVtbl tok_vtbl = {tok_QueryInterface, tok_AddRef, tok_Release, tok_SetObjectToken,
                                                tok_GetObjectToken};

static HRESULT STDMETHODCALLTYPE eng_QueryInterface(void *iface, REFIID riid, void **out) {
  return engine_qi(from_eng(iface), riid, out);
}
static ULONG STDMETHODCALLTYPE eng_AddRef(void *iface) { return InterlockedIncrement(&from_eng(iface)->ref); }
static ULONG STDMETHODCALLTYPE eng_Release(void *iface) { return engine_release(from_eng(iface)); }

static bool site_aborted(void *context) {
  Site *site = context;
  return (site->v->GetActions(site) & SPVES_ABORT_) != 0;
}

static HRESULT site_write(void *context, const void *data, ULONG bytes, ULONG *written) {
  Site *site = context;
  return site->v->Write(site, data, bytes, written);
}

static HRESULT STDMETHODCALLTYPE eng_Speak(void *iface, DWORD flags, REFGUID format_id, const WAVEFORMATEX *wfx,
                                           const SPVTEXTFRAG_ *frags, Site *site) {
  Engine *e = from_eng(iface);
  (void)flags;
  (void)format_id;
  // The fragments' text in order, one space between them; bookmarks, silences and the like have none.
  ULONG len = 0;
  for (const SPVTEXTFRAG_ *f = frags; f; f = f->pNext) len += f->ulTextLen + 1;
  WCHAR *text = mem_alloc((SIZE_T)(len + 1) * sizeof(WCHAR));
  if (!text) return E_OUTOFMEMORY;
  ULONG o = 0;
  LONG rate_adj = 0;
  ULONG frag_volume = 100;
  bool first = true;
  for (const SPVTEXTFRAG_ *f = frags; f; f = f->pNext) {
    SPVACTIONS a = f->State.eAction;
    if (a != SPVA_Speak && a != SPVA_SpellOut && a != SPVA_Pronounce) continue;
    if (first) {
      rate_adj = f->State.RateAdj;
      frag_volume = f->State.Volume;
      first = false;
    }
    if (o > 0) text[o++] = L' ';
    for (ULONG i = 0; i < f->ulTextLen; ++i) text[o++] = f->pTextStart[i];
  }
  text[o] = 0;

  LONG rate = 0;
  USHORT volume = 100;
  site->v->GetRate(site, &rate);
  site->v->GetVolume(site, &volume);
  rate += rate_adj;
  if (rate < -10) rate = -10;
  if (rate > 10) rate = 10;
  int vol = (int)(volume * (frag_volume > 100 ? 100 : frag_volume) / 100);

  EnterCriticalSection(&e->cs);
  WCHAR *voice = wstr_dup(e->voice ? e->voice : L"", -1);
  LeaveCriticalSection(&e->cs);

  HRESULT hr = S_OK;
  if (o == 0) {
    // nothing to say
  } else if (e->speakers) {
    sapi_log("engine: saying %d characters", (int)o);
    say_and_wait(text, site_aborted, site);
  } else {
    sapi_log("engine: rendering %d characters at %lu Hz", (int)o, wfx ? wfx->nSamplesPerSec : 0);
    hr = render_to(site_write, site, wfx, text, voice, (int)rate, vol, site_aborted, site, NULL);
  }
  mem_free(voice);
  mem_free(text);
  return hr;
}

static HRESULT STDMETHODCALLTYPE eng_GetOutputFormat(void *iface, const GUID *target_id, const WAVEFORMATEX *target,
                                                     GUID *out_id, WAVEFORMATEX **out) {
  Engine *e = from_eng(iface);
  static const WAVEFORMATEX fallback = {WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0};
  bool speakers = !target_id || !target || !IsEqualGUID(target_id, &SPDFID_WaveFormatEx_);
  e->speakers = speakers;
  *out = CoTaskMemAlloc(sizeof(WAVEFORMATEX));
  if (!*out) return E_OUTOFMEMORY;
  // A stream gets its own format when the helper can render it (SAPI converts anything else).
  bool usable = !speakers && target->wFormatTag == WAVE_FORMAT_PCM &&
                (target->wBitsPerSample == 8 || target->wBitsPerSample == 16) &&
                (target->nChannels == 1 || target->nChannels == 2) && target->nSamplesPerSec >= 4000 &&
                target->nSamplesPerSec <= 192000;
  **out = usable ? *target : fallback;
  (*out)->cbSize = 0;
  *out_id = SPDFID_WaveFormatEx_;
  sapi_log("engine: output to %s", speakers ? "the speakers" : "a stream");
  return S_OK;
}

static const EngineVtbl eng_vtbl = {eng_QueryInterface, eng_AddRef, eng_Release, eng_Speak, eng_GetOutputFormat};

HRESULT engine_create(REFIID riid, void **out) {
  Engine *e = mem_zalloc(sizeof *e);
  if (!e) return E_OUTOFMEMORY;
  e->ISpObjectWithToken_iface.lpVtbl = (ISpObjectWithTokenVtbl *)&tok_vtbl;
  e->ISpTTSEngine_iface.lpVtbl = &eng_vtbl;
  e->ref = 1;
  e->speakers = true;
  InitializeCriticalSection(&e->cs);
  module_lock();
  HRESULT hr = engine_qi(e, riid, out);
  engine_release(e);
  return hr;
}
