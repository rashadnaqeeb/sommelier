// SpMemoryStream and SpFileStream, which Wine does not have (the first) or cannot open (the second),
// and the automation objects for their audio formats. Both streams also answer as ISpStream, for C++ callers.
//
// A stream holds audio in the format it is given (22 kHz 16-bit mono until told otherwise); a voice speaking into
// it asks for that format. A file stream opened for writing is a WAV file, its header finished on Close; one opened
// for reading may be a WAV file or raw data.
#include "sapi_private.h"

#define WAV_HEADER_BYTES 44

static const WAVEFORMATEX default_wfx = {WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0};
static const DWORD saft_rates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};

bool saft_to_wfx(SpeechAudioFormatType type, WAVEFORMATEX *wfx) {
  if (type == SAFTDefault) type = SAFT22kHz16BitMono;
  if (type < SAFT8kHz8BitMono || type > SAFT48kHz16BitStereo) return false;
  int i = type - SAFT8kHz8BitMono;
  wfx->wFormatTag = WAVE_FORMAT_PCM;
  wfx->nChannels = (i & 1) ? 2 : 1;
  wfx->wBitsPerSample = (i & 2) ? 16 : 8;
  wfx->nSamplesPerSec = saft_rates[i / 4];
  wfx->nBlockAlign = (WORD)(wfx->nChannels * wfx->wBitsPerSample / 8);
  wfx->nAvgBytesPerSec = wfx->nSamplesPerSec * wfx->nBlockAlign;
  wfx->cbSize = 0;
  return true;
}

SpeechAudioFormatType wfx_to_saft(const GUID *id, const WAVEFORMATEX *wfx) {
  if (IsEqualGUID(id, &SPDFID_Text_)) return SAFTText;
  if (!IsEqualGUID(id, &SPDFID_WaveFormatEx_)) return SAFTNoAssignedFormat;
  if (wfx->wFormatTag != WAVE_FORMAT_PCM) return SAFTExtendedAudioFormat;
  for (int r = 0; r < (int)(sizeof saft_rates / sizeof *saft_rates); ++r)
    if (saft_rates[r] == wfx->nSamplesPerSec && (wfx->wBitsPerSample == 8 || wfx->wBitsPerSample == 16) &&
        (wfx->nChannels == 1 || wfx->nChannels == 2))
      return (SpeechAudioFormatType)(SAFT8kHz8BitMono + r * 4 + (wfx->wBitsPerSample == 16 ? 2 : 0) +
                                     (wfx->nChannels == 2 ? 1 : 0));
  return SAFTNonStandardFormat;
}

static void tidy_wfx(WAVEFORMATEX *w) {
  if (w->wFormatTag == WAVE_FORMAT_PCM) {
    w->nBlockAlign = (WORD)(w->nChannels * w->wBitsPerSample / 8);
    w->nAvgBytesPerSec = w->nSamplesPerSec * w->nBlockAlign;
    w->cbSize = 0;
  }
}

// ---- ISpeechWaveFormatEx: a WAVEFORMATEX on its own ----

typedef struct {
  ISpeechWaveFormatEx ISpeechWaveFormatEx_iface;
  LONG ref;
  WAVEFORMATEX wfx;
} WaveFormat;

static WaveFormat *from_wf(ISpeechWaveFormatEx *iface) { return (WaveFormat *)iface; }
static HRESULT WINAPI wf_QueryInterface(ISpeechWaveFormatEx *iface, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_ISpeechWaveFormatEx)) {
    *out = iface;
    InterlockedIncrement(&from_wf(iface)->ref);
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI wf_AddRef(ISpeechWaveFormatEx *iface) { return InterlockedIncrement(&from_wf(iface)->ref); }
static ULONG WINAPI wf_Release(ISpeechWaveFormatEx *iface) {
  WaveFormat *w = from_wf(iface);
  LONG r = InterlockedDecrement(&w->ref);
  if (!r) {
    mem_free(w);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI wf_GetTypeInfoCount(ISpeechWaveFormatEx *iface, UINT *n) {
  (void)iface;
  *n = 1;
  return S_OK;
}
static HRESULT WINAPI wf_GetTypeInfo(ISpeechWaveFormatEx *iface, UINT i, LCID lcid, ITypeInfo **ti) {
  (void)iface;
  (void)lcid;
  return disp_GetTypeInfo(&IID_ISpeechWaveFormatEx, i, ti);
}
static HRESULT WINAPI wf_GetIDsOfNames(ISpeechWaveFormatEx *iface, REFIID riid, LPOLESTR *names, UINT n, LCID lcid,
                                       DISPID *ids) {
  (void)iface;
  (void)riid;
  (void)lcid;
  return disp_GetIDsOfNames(&IID_ISpeechWaveFormatEx, names, n, ids);
}
static HRESULT WINAPI wf_Invoke(ISpeechWaveFormatEx *iface, DISPID id, REFIID riid, LCID lcid, WORD flags,
                                DISPPARAMS *p, VARIANT *r, EXCEPINFO *e, UINT *a) {
  (void)riid;
  (void)lcid;
  return disp_Invoke(&IID_ISpeechWaveFormatEx, iface, id, flags, p, r, e, a);
}
#define WF_PROP(name, type, field)                                                      \
  static HRESULT WINAPI wf_get_##name(ISpeechWaveFormatEx *iface, type *v) {            \
    if (!v) return E_POINTER;                                                           \
    *v = (type)from_wf(iface)->wfx.field;                                               \
    return S_OK;                                                                        \
  }                                                                                     \
  static HRESULT WINAPI wf_put_##name(ISpeechWaveFormatEx *iface, type v) {             \
    from_wf(iface)->wfx.field = v;                                                      \
    return S_OK;                                                                        \
  }
WF_PROP(FormatTag, short, wFormatTag)
WF_PROP(Channels, short, nChannels)
WF_PROP(SamplesPerSec, LONG, nSamplesPerSec)
WF_PROP(AvgBytesPerSec, LONG, nAvgBytesPerSec)
WF_PROP(BlockAlign, short, nBlockAlign)
WF_PROP(BitsPerSample, short, wBitsPerSample)
static HRESULT WINAPI wf_get_ExtraData(ISpeechWaveFormatEx *iface, VARIANT *v) {
  (void)iface;
  if (!v) return E_POINTER;
  VariantInit(v);   // PCM has none
  return S_OK;
}
static HRESULT WINAPI wf_put_ExtraData(ISpeechWaveFormatEx *iface, VARIANT v) {
  (void)iface;
  (void)v;
  return S_OK;
}
static const ISpeechWaveFormatExVtbl wf_vtbl = {
    wf_QueryInterface, wf_AddRef, wf_Release, wf_GetTypeInfoCount, wf_GetTypeInfo, wf_GetIDsOfNames, wf_Invoke,
    wf_get_FormatTag, wf_put_FormatTag, wf_get_Channels, wf_put_Channels, wf_get_SamplesPerSec, wf_put_SamplesPerSec,
    wf_get_AvgBytesPerSec, wf_put_AvgBytesPerSec, wf_get_BlockAlign, wf_put_BlockAlign, wf_get_BitsPerSample,
    wf_put_BitsPerSample, wf_get_ExtraData, wf_put_ExtraData,
};

HRESULT wave_format_create(const WAVEFORMATEX *wfx, ISpeechWaveFormatEx **out) {
  if (!out) return E_POINTER;
  WaveFormat *w = mem_zalloc(sizeof *w);
  if (!w) return E_OUTOFMEMORY;
  w->ISpeechWaveFormatEx_iface.lpVtbl = (ISpeechWaveFormatExVtbl *)&wf_vtbl;
  w->ref = 1;
  w->wfx = *wfx;
  w->wfx.cbSize = 0;
  module_lock();
  *out = &w->ISpeechWaveFormatEx_iface;
  return S_OK;
}

bool wave_format_read(ISpeechWaveFormatEx *w, WAVEFORMATEX *wfx) {
  if (!w) return false;
  if (w->lpVtbl == &wf_vtbl) {
    *wfx = from_wf(w)->wfx;
    return true;
  }
  short tag = 0, ch = 0, align = 0, bits = 0;
  LONG rate = 0, avg = 0;
  if (FAILED(ISpeechWaveFormatEx_get_FormatTag(w, &tag)) || FAILED(ISpeechWaveFormatEx_get_Channels(w, &ch)) ||
      FAILED(ISpeechWaveFormatEx_get_SamplesPerSec(w, &rate)) || FAILED(ISpeechWaveFormatEx_get_BitsPerSample(w, &bits)))
    return false;
  ISpeechWaveFormatEx_get_AvgBytesPerSec(w, &avg);
  ISpeechWaveFormatEx_get_BlockAlign(w, &align);
  wfx->wFormatTag = (WORD)tag;
  wfx->nChannels = (WORD)ch;
  wfx->nSamplesPerSec = (DWORD)rate;
  wfx->nAvgBytesPerSec = (DWORD)avg;
  wfx->nBlockAlign = (WORD)align;
  wfx->wBitsPerSample = (WORD)bits;
  wfx->cbSize = 0;
  return true;
}

// ---- ISpeechAudioFormat: a view of a stream's format, or one of its own ----

typedef struct {
  ISpeechAudioFormat ISpeechAudioFormat_iface;
  LONG ref;
  IUnknown *owner;        // keeps the slot's stream alive; NULL when the slot is own
  FormatSlot *slot;
  FormatSlot own;
  CRITICAL_SECTION own_lock;
} AudioFormat;

static AudioFormat *from_af(ISpeechAudioFormat *iface) { return (AudioFormat *)iface; }
static HRESULT WINAPI af_QueryInterface(ISpeechAudioFormat *iface, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_ISpeechAudioFormat)) {
    *out = iface;
    InterlockedIncrement(&from_af(iface)->ref);
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI af_AddRef(ISpeechAudioFormat *iface) { return InterlockedIncrement(&from_af(iface)->ref); }
static ULONG WINAPI af_Release(ISpeechAudioFormat *iface) {
  AudioFormat *f = from_af(iface);
  LONG r = InterlockedDecrement(&f->ref);
  if (!r) {
    if (f->owner)
      IUnknown_Release(f->owner);
    else
      DeleteCriticalSection(&f->own_lock);
    mem_free(f);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI af_GetTypeInfoCount(ISpeechAudioFormat *iface, UINT *n) {
  (void)iface;
  *n = 1;
  return S_OK;
}
static HRESULT WINAPI af_GetTypeInfo(ISpeechAudioFormat *iface, UINT i, LCID lcid, ITypeInfo **ti) {
  (void)iface;
  (void)lcid;
  return disp_GetTypeInfo(&IID_ISpeechAudioFormat, i, ti);
}
static HRESULT WINAPI af_GetIDsOfNames(ISpeechAudioFormat *iface, REFIID riid, LPOLESTR *names, UINT n, LCID lcid,
                                       DISPID *ids) {
  (void)iface;
  (void)riid;
  (void)lcid;
  return disp_GetIDsOfNames(&IID_ISpeechAudioFormat, names, n, ids);
}
static HRESULT WINAPI af_Invoke(ISpeechAudioFormat *iface, DISPID id, REFIID riid, LCID lcid, WORD flags,
                                DISPPARAMS *p, VARIANT *r, EXCEPINFO *e, UINT *a) {
  (void)riid;
  (void)lcid;
  return disp_Invoke(&IID_ISpeechAudioFormat, iface, id, flags, p, r, e, a);
}
static HRESULT WINAPI af_get_Type(ISpeechAudioFormat *iface, SpeechAudioFormatType *type) {
  FormatSlot *s = from_af(iface)->slot;
  if (!type) return E_POINTER;
  EnterCriticalSection(s->lock);
  *type = wfx_to_saft(&s->id, &s->wfx);
  LeaveCriticalSection(s->lock);
  return S_OK;
}
static HRESULT WINAPI af_put_Type(ISpeechAudioFormat *iface, SpeechAudioFormatType type) {
  FormatSlot *s = from_af(iface)->slot;
  WAVEFORMATEX w;
  if (type == SAFTText) {
    EnterCriticalSection(s->lock);
    s->id = SPDFID_Text_;
    LeaveCriticalSection(s->lock);
    return S_OK;
  }
  if (!saft_to_wfx(type, &w)) return E_INVALIDARG;
  EnterCriticalSection(s->lock);
  s->id = SPDFID_WaveFormatEx_;
  s->wfx = w;
  LeaveCriticalSection(s->lock);
  return S_OK;
}
static HRESULT WINAPI af_get_Guid(ISpeechAudioFormat *iface, BSTR *guid) {
  FormatSlot *s = from_af(iface)->slot;
  WCHAR g[40];
  if (!guid) return E_POINTER;
  EnterCriticalSection(s->lock);
  StringFromGUID2(&s->id, g, 40);
  LeaveCriticalSection(s->lock);
  *guid = SysAllocString(g);
  return *guid ? S_OK : E_OUTOFMEMORY;
}
static HRESULT WINAPI af_put_Guid(ISpeechAudioFormat *iface, BSTR guid) {
  FormatSlot *s = from_af(iface)->slot;
  GUID g;
  HRESULT hr = CLSIDFromString(guid, &g);
  if (FAILED(hr)) return hr;
  EnterCriticalSection(s->lock);
  s->id = g;
  LeaveCriticalSection(s->lock);
  return S_OK;
}
static HRESULT WINAPI af_GetWaveFormatEx(ISpeechAudioFormat *iface, ISpeechWaveFormatEx **out) {
  FormatSlot *s = from_af(iface)->slot;
  WAVEFORMATEX w;
  EnterCriticalSection(s->lock);
  w = s->wfx;
  LeaveCriticalSection(s->lock);
  return wave_format_create(&w, out);
}
static HRESULT WINAPI af_SetWaveFormatEx(ISpeechAudioFormat *iface, ISpeechWaveFormatEx *in) {
  FormatSlot *s = from_af(iface)->slot;
  WAVEFORMATEX w;
  if (!wave_format_read(in, &w)) return E_INVALIDARG;
  tidy_wfx(&w);
  EnterCriticalSection(s->lock);
  s->id = SPDFID_WaveFormatEx_;
  s->wfx = w;
  LeaveCriticalSection(s->lock);
  return S_OK;
}
static const ISpeechAudioFormatVtbl af_vtbl = {
    af_QueryInterface, af_AddRef, af_Release, af_GetTypeInfoCount, af_GetTypeInfo, af_GetIDsOfNames, af_Invoke,
    af_get_Type, af_put_Type, af_get_Guid, af_put_Guid, af_GetWaveFormatEx, af_SetWaveFormatEx,
};

HRESULT audio_format_create(IUnknown *owner, FormatSlot *slot, ISpeechAudioFormat **out) {
  if (!out) return E_POINTER;
  AudioFormat *f = mem_zalloc(sizeof *f);
  if (!f) return E_OUTOFMEMORY;
  f->ISpeechAudioFormat_iface.lpVtbl = (ISpeechAudioFormatVtbl *)&af_vtbl;
  f->ref = 1;
  if (owner && slot) {
    f->owner = owner;
    IUnknown_AddRef(owner);
    f->slot = slot;
  } else {
    InitializeCriticalSection(&f->own_lock);
    f->own.lock = &f->own_lock;
    f->own.id = SPDFID_WaveFormatEx_;
    f->own.wfx = default_wfx;
    f->slot = &f->own;
  }
  module_lock();
  *out = &f->ISpeechAudioFormat_iface;
  return S_OK;
}

// Read an ISpeechAudioFormat someone hands over (ours or not) into a slot.
static HRESULT format_from(ISpeechAudioFormat *in, FormatSlot *slot) {
  SpeechAudioFormatType type;
  WAVEFORMATEX w;
  if (!in) return E_INVALIDARG;
  if (in->lpVtbl == &af_vtbl) {
    FormatSlot *src = from_af(in)->slot;
    EnterCriticalSection(src->lock);
    GUID id = src->id;
    w = src->wfx;
    LeaveCriticalSection(src->lock);
    EnterCriticalSection(slot->lock);
    slot->id = id;
    slot->wfx = w;
    LeaveCriticalSection(slot->lock);
    return S_OK;
  }
  HRESULT hr = ISpeechAudioFormat_get_Type(in, &type);
  if (FAILED(hr)) return hr;
  if (type == SAFTText) {
    EnterCriticalSection(slot->lock);
    slot->id = SPDFID_Text_;
    LeaveCriticalSection(slot->lock);
    return S_OK;
  }
  if (!saft_to_wfx(type, &w)) {
    ISpeechWaveFormatEx *wf = NULL;
    hr = ISpeechAudioFormat_GetWaveFormatEx(in, &wf);
    bool ok = SUCCEEDED(hr) && wave_format_read(wf, &w);
    if (wf) ISpeechWaveFormatEx_Release(wf);
    if (!ok) return E_INVALIDARG;
  }
  EnterCriticalSection(slot->lock);
  slot->id = SPDFID_WaveFormatEx_;
  slot->wfx = w;
  LeaveCriticalSection(slot->lock);
  return S_OK;
}

// ---- the streams ----

typedef struct {
  ISpStream ISpStream_iface;
  ISpeechBaseStream ISpeechBaseStream_iface;   // ISpeechMemoryStream or ISpeechFileStream
  LONG ref;
  IUnknown *ftm;          // the free-threaded marshaler: a voice's thread writes into the stream as it is
  bool is_file;           // reads and writes go to a file
  bool file_class;        // made as SpFileStream (ISpeechFileStream), not SpMemoryStream; never changes
  CRITICAL_SECTION cs;
  FormatSlot format;
  ULONGLONG pos;          // within the audio data
  // memory
  BYTE *data;
  SIZE_T size, room;
  // file
  HANDLE file;
  bool writable;
  bool wav;               // a WAV header is in front of the data, finished on Close
  ULONGLONG data_offset, data_size;
  // a stream from SetBaseStream (C++): reads and writes go to it
  IStream *base;
} Stream;

static Stream *from_sp(ISpStream *iface) { return CONTAINING_RECORD(iface, Stream, ISpStream_iface); }
static Stream *from_sb(ISpeechBaseStream *iface) { return CONTAINING_RECORD(iface, Stream, ISpeechBaseStream_iface); }

static HRESULT WINAPI sp_QueryInterface(ISpStream *iface, REFIID riid, void **out) {
  Stream *s = from_sp(iface);
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ISequentialStream) || IsEqualIID(riid, &IID_IStream) ||
      IsEqualIID(riid, &IID_ISpStreamFormat) || IsEqualIID(riid, &IID_ISpStream)) {
    *out = &s->ISpStream_iface;
  } else if (IsEqualIID(riid, &IID_IMarshal) && s->ftm) {
    return IUnknown_QueryInterface(s->ftm, riid, out);
  } else if (IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_ISpeechBaseStream) ||
             (!s->file_class && IsEqualIID(riid, &IID_ISpeechMemoryStream)) ||
             (s->file_class && IsEqualIID(riid, &IID_ISpeechFileStream))) {
    *out = &s->ISpeechBaseStream_iface;
  } else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&s->ref);
  return S_OK;
}
static ULONG WINAPI sp_AddRef(ISpStream *iface) { return InterlockedIncrement(&from_sp(iface)->ref); }

static void finish_file(Stream *s);

static ULONG WINAPI sp_Release(ISpStream *iface) {
  Stream *s = from_sp(iface);
  LONG r = InterlockedDecrement(&s->ref);
  if (!r) {
    finish_file(s);
    if (s->base) IStream_Release(s->base);
    if (s->ftm) IUnknown_Release(s->ftm);
    mem_free(s->data);
    DeleteCriticalSection(&s->cs);
    mem_free(s);
    module_unlock();
  }
  return r;
}

static bool file_at(Stream *s, ULONGLONG offset) {
  LARGE_INTEGER li;
  li.QuadPart = (LONGLONG)offset;
  return SetFilePointerEx(s->file, li, NULL, FILE_BEGIN) != 0;
}

static void put_le(BYTE *p, DWORD v, int bytes) {
  for (int i = 0; i < bytes; ++i) p[i] = (BYTE)(v >> (8 * i));
}

static bool write_wav_header(Stream *s) {
  BYTE h[WAV_HEADER_BYTES];
  const WAVEFORMATEX *w = &s->format.wfx;
  DWORD data = s->data_size > 0xffffffffull - 36 ? 0xffffffffu - 36 : (DWORD)s->data_size;
  memcpy(h, "RIFF", 4);
  put_le(h + 4, 36 + data, 4);
  memcpy(h + 8, "WAVEfmt ", 8);
  put_le(h + 16, 16, 4);
  put_le(h + 20, w->wFormatTag, 2);
  put_le(h + 22, w->nChannels, 2);
  put_le(h + 24, w->nSamplesPerSec, 4);
  put_le(h + 28, w->nAvgBytesPerSec, 4);
  put_le(h + 32, w->nBlockAlign, 2);
  put_le(h + 34, w->wBitsPerSample, 2);
  memcpy(h + 36, "data", 4);
  put_le(h + 40, data, 4);
  DWORD wrote = 0;
  return file_at(s, 0) && WriteFile(s->file, h, sizeof h, &wrote, NULL) && wrote == sizeof h;
}

// The two sizes in a WAV file's header, the RIFF chunk's and the data chunk's, brought up to date in place: the
// data chunk need not start at byte 44 in a file opened rather than created.
static void update_wav_sizes(Stream *s) {
  LARGE_INTEGER size;
  if (!GetFileSizeEx(s->file, &size) || size.QuadPart < 12 || s->data_offset < 8) return;
  BYTE b[4];
  DWORD wrote;
  ULONGLONG riff = (ULONGLONG)size.QuadPart - 8, data = s->data_size;
  put_le(b, riff > 0xffffffffull ? 0xffffffffu : (DWORD)riff, 4);
  if (file_at(s, 4)) WriteFile(s->file, b, 4, &wrote, NULL);
  put_le(b, data > 0xffffffffull ? 0xffffffffu : (DWORD)data, 4);
  if (file_at(s, s->data_offset - 4)) WriteFile(s->file, b, 4, &wrote, NULL);
}

// With s->cs held, or when nothing else can reach s.
static void finish_file(Stream *s) {
  if (s->file == NULL || s->file == INVALID_HANDLE_VALUE) return;
  if (s->writable && s->wav) update_wav_sizes(s);
  CloseHandle(s->file);
  s->file = NULL;
}

static DWORD get_le(const BYTE *p, int bytes) {
  DWORD v = 0;
  for (int i = bytes - 1; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}

// A file opened for reading: a WAV file's format and where its data is, or else the whole file as data.
static void read_wav_header(Stream *s) {
  LARGE_INTEGER size;
  GetFileSizeEx(s->file, &size);
  s->data_offset = 0;
  s->data_size = (ULONGLONG)size.QuadPart;
  s->wav = false;
  BYTE h[12];
  DWORD got = 0;
  if (!file_at(s, 0) || !ReadFile(s->file, h, 12, &got, NULL) || got < 12 || memcmp(h, "RIFF", 4) ||
      memcmp(h + 8, "WAVE", 4))
    return;
  ULONGLONG at = 12;
  while (at + 8 <= (ULONGLONG)size.QuadPart) {
    BYTE c[8];
    if (!file_at(s, at) || !ReadFile(s->file, c, 8, &got, NULL) || got < 8) return;
    DWORD len = get_le(c + 4, 4);
    if (!memcmp(c, "fmt ", 4) && len >= 16) {
      BYTE f[16];
      if (!ReadFile(s->file, f, 16, &got, NULL) || got < 16) return;
      WAVEFORMATEX *w = &s->format.wfx;
      w->wFormatTag = (WORD)get_le(f, 2);
      w->nChannels = (WORD)get_le(f + 2, 2);
      w->nSamplesPerSec = get_le(f + 4, 4);
      w->nAvgBytesPerSec = get_le(f + 8, 4);
      w->nBlockAlign = (WORD)get_le(f + 12, 2);
      w->wBitsPerSample = (WORD)get_le(f + 14, 2);
      w->cbSize = 0;
      s->format.id = SPDFID_WaveFormatEx_;
    } else if (!memcmp(c, "data", 4)) {
      s->data_offset = at + 8;
      ULONGLONG left = (ULONGLONG)size.QuadPart - s->data_offset;
      s->data_size = len < left ? len : left;
      s->wav = true;
      return;
    }
    at += 8 + len + (len & 1);
  }
}

static HRESULT open_file(Stream *s, const WCHAR *name, SPFILEMODE mode) {
  if (!name) return E_INVALIDARG;
  finish_file(s);
  bool write = mode != SPFM_OPEN_READONLY;
  DWORD disposition = mode == SPFM_OPEN_READONLY || mode == SPFM_OPEN_READWRITE ? OPEN_EXISTING : CREATE_ALWAYS;
  HANDLE f = CreateFileW(name, GENERIC_READ | (write ? GENERIC_WRITE : 0), FILE_SHARE_READ, NULL, disposition,
                         FILE_ATTRIBUTE_NORMAL, NULL);
  if (f == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
  s->file = f;
  s->writable = write;
  s->pos = 0;
  if (disposition == OPEN_EXISTING) {
    read_wav_header(s);
  } else {
    // A new file: a WAV file when the format is audio, finished on Close; text is written as it comes.
    s->wav = IsEqualGUID(&s->format.id, &SPDFID_WaveFormatEx_);
    s->data_offset = s->wav ? WAV_HEADER_BYTES : 0;
    s->data_size = 0;
    if (s->wav && !write_wav_header(s)) {
      CloseHandle(f);
      s->file = NULL;
      return E_FAIL;
    }
  }
  return S_OK;
}

static HRESULT stream_read(Stream *s, void *pv, ULONG cb, ULONG *read) {
  ULONG got = 0;
  HRESULT hr = S_OK;
  if (!pv) return STG_E_INVALIDPOINTER;
  EnterCriticalSection(&s->cs);
  if (s->base) {
    hr = IStream_Read(s->base, pv, cb, &got);
  } else if (s->is_file) {
    if (!s->file) {
      hr = SPERR_UNINITIALIZED;
    } else if (s->pos < s->data_size) {
      ULONGLONG left = s->data_size - s->pos;
      DWORD want = cb < left ? cb : (DWORD)left;
      if (!file_at(s, s->data_offset + s->pos) || !ReadFile(s->file, pv, want, &got, NULL)) hr = STG_E_READFAULT;
      s->pos += got;
    }
  } else if (s->pos < s->size) {
    SIZE_T left = s->size - (SIZE_T)s->pos;
    got = cb < left ? cb : (ULONG)left;
    memcpy(pv, s->data + s->pos, got);
    s->pos += got;
  }
  LeaveCriticalSection(&s->cs);
  if (read) *read = got;
  return hr;
}

static HRESULT stream_write(Stream *s, const void *pv, ULONG cb, ULONG *written) {
  ULONG put = 0;
  HRESULT hr = S_OK;
  if (!pv) return STG_E_INVALIDPOINTER;
  EnterCriticalSection(&s->cs);
  if (s->base) {
    hr = IStream_Write(s->base, pv, cb, &put);
  } else if (s->is_file) {
    if (!s->file) {
      hr = SPERR_UNINITIALIZED;
    } else if (!s->writable) {
      hr = STG_E_ACCESSDENIED;
    } else {
      if (!file_at(s, s->data_offset + s->pos) || !WriteFile(s->file, pv, cb, &put, NULL)) hr = STG_E_WRITEFAULT;
      s->pos += put;
      if (s->pos > s->data_size) s->data_size = s->pos;
    }
  } else {
    SIZE_T end = (SIZE_T)s->pos + cb;
    if (end > s->room) {
      SIZE_T room = s->room ? s->room : 64 * 1024;
      while (room < end) room *= 2;
      BYTE *data = mem_realloc(s->data, room);
      if (!data) hr = E_OUTOFMEMORY;
      else {
        s->data = data;
        s->room = room;
      }
    }
    if (SUCCEEDED(hr)) {
      if (s->pos > s->size) memset(s->data + s->size, 0, (SIZE_T)s->pos - s->size);
      memcpy(s->data + s->pos, pv, cb);
      s->pos += cb;
      if (s->pos > s->size) s->size = (SIZE_T)s->pos;
      put = cb;
    }
  }
  LeaveCriticalSection(&s->cs);
  if (written) *written = put;
  return hr;
}

static HRESULT stream_seek(Stream *s, LONGLONG move, DWORD origin, ULONGLONG *newpos) {
  HRESULT hr = S_OK;
  EnterCriticalSection(&s->cs);
  if (s->base) {
    LARGE_INTEGER li;
    ULARGE_INTEGER np;
    li.QuadPart = move;
    hr = IStream_Seek(s->base, li, origin, &np);
    if (newpos) *newpos = np.QuadPart;
  } else {
    LONGLONG size = (LONGLONG)(s->is_file ? s->data_size : s->size);
    LONGLONG at = origin == STREAM_SEEK_SET ? move : origin == STREAM_SEEK_CUR ? (LONGLONG)s->pos + move
                  : origin == STREAM_SEEK_END                                  ? size + move
                                                                                : -1;
    if (origin > STREAM_SEEK_END) hr = STG_E_INVALIDFUNCTION;
    else if (at < 0) hr = STG_E_INVALIDFUNCTION;
    else s->pos = (ULONGLONG)at;
    if (newpos) *newpos = s->pos;
  }
  LeaveCriticalSection(&s->cs);
  return hr;
}

static HRESULT WINAPI sp_Read(ISpStream *iface, void *pv, ULONG cb, ULONG *read) { return stream_read(from_sp(iface), pv, cb, read); }
static HRESULT WINAPI sp_Write(ISpStream *iface, const void *pv, ULONG cb, ULONG *written) {
  return stream_write(from_sp(iface), pv, cb, written);
}
static HRESULT WINAPI sp_Seek(ISpStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *newpos) {
  ULONGLONG np = 0;
  HRESULT hr = stream_seek(from_sp(iface), move.QuadPart, origin, &np);
  if (newpos) newpos->QuadPart = np;
  return hr;
}
static HRESULT WINAPI sp_SetSize(ISpStream *iface, ULARGE_INTEGER size) {
  Stream *s = from_sp(iface);
  HRESULT hr = S_OK;
  EnterCriticalSection(&s->cs);
  if (s->base) {
    hr = IStream_SetSize(s->base, size);
  } else if (!s->is_file) {
    if (size.QuadPart > s->room) {
      BYTE *data = mem_realloc(s->data, (SIZE_T)size.QuadPart);
      if (!data) hr = E_OUTOFMEMORY;
      else {
        s->data = data;
        s->room = (SIZE_T)size.QuadPart;
      }
    }
    if (SUCCEEDED(hr)) {
      if (size.QuadPart > s->size) memset(s->data + s->size, 0, (SIZE_T)size.QuadPart - s->size);
      s->size = (SIZE_T)size.QuadPart;
    }
  } else {
    hr = STG_E_INVALIDFUNCTION;
  }
  LeaveCriticalSection(&s->cs);
  return hr;
}
static HRESULT WINAPI sp_CopyTo(ISpStream *iface, IStream *to, ULARGE_INTEGER cb, ULARGE_INTEGER *read,
                                ULARGE_INTEGER *written) {
  BYTE buf[4096];
  ULONGLONG total_r = 0, total_w = 0, left = cb.QuadPart;
  HRESULT hr = S_OK;
  while (left > 0) {
    ULONG got = 0, put = 0;
    hr = sp_Read(iface, buf, left < sizeof buf ? (ULONG)left : sizeof buf, &got);
    if (FAILED(hr) || got == 0) break;
    total_r += got;
    hr = IStream_Write(to, buf, got, &put);
    total_w += put;
    if (FAILED(hr)) break;
    left -= got;
  }
  if (read) read->QuadPart = total_r;
  if (written) written->QuadPart = total_w;
  return hr;
}
static HRESULT WINAPI sp_Commit(ISpStream *iface, DWORD flags) {
  Stream *s = from_sp(iface);
  (void)flags;
  EnterCriticalSection(&s->cs);
  if (s->base) IStream_Commit(s->base, flags);
  else if (s->file && s->writable && s->wav) update_wav_sizes(s);
  LeaveCriticalSection(&s->cs);
  return S_OK;
}
static HRESULT WINAPI sp_Revert(ISpStream *iface) {
  (void)iface;
  return S_OK;
}
static HRESULT WINAPI sp_LockRegion(ISpStream *iface, ULARGE_INTEGER off, ULARGE_INTEGER cb, DWORD type) {
  (void)iface;
  (void)off;
  (void)cb;
  (void)type;
  return STG_E_INVALIDFUNCTION;
}
static HRESULT WINAPI sp_UnlockRegion(ISpStream *iface, ULARGE_INTEGER off, ULARGE_INTEGER cb, DWORD type) {
  (void)iface;
  (void)off;
  (void)cb;
  (void)type;
  return STG_E_INVALIDFUNCTION;
}
static HRESULT WINAPI sp_Stat(ISpStream *iface, STATSTG *st, DWORD flags) {
  Stream *s = from_sp(iface);
  (void)flags;
  if (!st) return STG_E_INVALIDPOINTER;
  memset(st, 0, sizeof *st);
  st->type = STGTY_STREAM;
  EnterCriticalSection(&s->cs);
  HRESULT hr = S_OK;
  if (s->base)
    hr = IStream_Stat(s->base, st, STATFLAG_NONAME);
  else
    st->cbSize.QuadPart = s->is_file ? s->data_size : s->size;
  LeaveCriticalSection(&s->cs);
  return hr;
}
static HRESULT WINAPI sp_Clone(ISpStream *iface, IStream **out) {
  (void)iface;
  *out = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI sp_GetFormat(ISpStream *iface, GUID *id, WAVEFORMATEX **wfx) {
  Stream *s = from_sp(iface);
  if (!id || !wfx) return E_POINTER;
  *wfx = NULL;
  EnterCriticalSection(&s->cs);
  *id = s->format.id;
  HRESULT hr = S_OK;
  if (IsEqualGUID(id, &SPDFID_WaveFormatEx_)) {
    *wfx = CoTaskMemAlloc(sizeof(WAVEFORMATEX));
    if (*wfx) **wfx = s->format.wfx;
    else hr = E_OUTOFMEMORY;
  }
  LeaveCriticalSection(&s->cs);
  return hr;
}
static HRESULT WINAPI sp_SetBaseStream(ISpStream *iface, IStream *base, REFGUID id, const WAVEFORMATEX *wfx) {
  Stream *s = from_sp(iface);
  if (IsEqualGUID(id, &SPDFID_WaveFormatEx_) && !wfx) return E_INVALIDARG;
  EnterCriticalSection(&s->cs);
  if (s->base) IStream_Release(s->base);
  s->base = base;
  if (base) IStream_AddRef(base);
  s->format.id = *id;
  if (wfx) s->format.wfx = *wfx;
  s->format.wfx.cbSize = 0;
  LeaveCriticalSection(&s->cs);
  return S_OK;
}
static HRESULT WINAPI sp_GetBaseStream(ISpStream *iface, IStream **base) {
  Stream *s = from_sp(iface);
  if (!base) return E_POINTER;
  EnterCriticalSection(&s->cs);
  *base = s->base;
  if (*base) IStream_AddRef(*base);
  LeaveCriticalSection(&s->cs);
  return *base ? S_OK : S_FALSE;
}
static HRESULT WINAPI sp_BindToFile(ISpStream *iface, LPCWSTR name, SPFILEMODE mode, const GUID *id,
                                    const WAVEFORMATEX *wfx, ULONGLONG interest) {
  Stream *s = from_sp(iface);
  (void)interest;
  EnterCriticalSection(&s->cs);
  if (id) s->format.id = *id;
  if (wfx) {
    s->format.wfx = *wfx;
    s->format.wfx.cbSize = 0;
  }
  bool was_file = s->is_file;
  s->is_file = true;   // a memory stream bound to a file becomes a file stream for its C++ callers
  HRESULT hr = open_file(s, name, mode);
  if (FAILED(hr)) s->is_file = was_file;
  LeaveCriticalSection(&s->cs);
  return hr;
}
static HRESULT WINAPI sp_Close(ISpStream *iface) {
  Stream *s = from_sp(iface);
  EnterCriticalSection(&s->cs);
  finish_file(s);
  if (s->base) {
    IStream_Release(s->base);
    s->base = NULL;
  }
  LeaveCriticalSection(&s->cs);
  return S_OK;
}
static const ISpStreamVtbl sp_vtbl = {
    sp_QueryInterface, sp_AddRef, sp_Release, sp_Read, sp_Write, sp_Seek, sp_SetSize, sp_CopyTo, sp_Commit,
    sp_Revert, sp_LockRegion, sp_UnlockRegion, sp_Stat, sp_Clone, sp_GetFormat, sp_SetBaseStream, sp_GetBaseStream,
    sp_BindToFile, sp_Close,
};

// ---- automation: ISpeechBaseStream, then the memory and file stream methods ----

static REFIID speech_iid(Stream *s) { return s->file_class ? &IID_ISpeechFileStream : &IID_ISpeechMemoryStream; }

static HRESULT WINAPI sb_QueryInterface(ISpeechBaseStream *iface, REFIID riid, void **out) {
  return sp_QueryInterface(&from_sb(iface)->ISpStream_iface, riid, out);
}
static ULONG WINAPI sb_AddRef(ISpeechBaseStream *iface) { return sp_AddRef(&from_sb(iface)->ISpStream_iface); }
static ULONG WINAPI sb_Release(ISpeechBaseStream *iface) { return sp_Release(&from_sb(iface)->ISpStream_iface); }
static HRESULT WINAPI sb_GetTypeInfoCount(ISpeechBaseStream *iface, UINT *n) {
  (void)iface;
  *n = 1;
  return S_OK;
}
static HRESULT WINAPI sb_GetTypeInfo(ISpeechBaseStream *iface, UINT i, LCID lcid, ITypeInfo **ti) {
  (void)lcid;
  return disp_GetTypeInfo(speech_iid(from_sb(iface)), i, ti);
}
static HRESULT WINAPI sb_GetIDsOfNames(ISpeechBaseStream *iface, REFIID riid, LPOLESTR *names, UINT n, LCID lcid,
                                       DISPID *ids) {
  (void)riid;
  (void)lcid;
  return disp_GetIDsOfNames(speech_iid(from_sb(iface)), names, n, ids);
}
static HRESULT WINAPI sb_Invoke(ISpeechBaseStream *iface, DISPID id, REFIID riid, LCID lcid, WORD flags,
                                DISPPARAMS *p, VARIANT *r, EXCEPINFO *e, UINT *a) {
  (void)riid;
  (void)lcid;
  return disp_Invoke(speech_iid(from_sb(iface)), iface, id, flags, p, r, e, a);
}
static HRESULT WINAPI sb_get_Format(ISpeechBaseStream *iface, ISpeechAudioFormat **out) {
  Stream *s = from_sb(iface);
  return audio_format_create((IUnknown *)&s->ISpStream_iface, &s->format, out);
}
static HRESULT WINAPI sb_putref_Format(ISpeechBaseStream *iface, ISpeechAudioFormat *format) {
  return format_from(format, &from_sb(iface)->format);
}

// The bytes of a byte array in a VARIANT (by value or by reference), locked; NULL when it holds none.
static SAFEARRAY *bytes_of(VARIANT *v, BYTE **data, LONG *count) {
  VARIANT *in = V_VT(v) == (VT_VARIANT | VT_BYREF) ? V_VARIANTREF(v) : v;
  SAFEARRAY *sa = NULL;
  if (V_VT(in) == (VT_ARRAY | VT_UI1)) sa = V_ARRAY(in);
  else if (V_VT(in) == (VT_ARRAY | VT_UI1 | VT_BYREF)) sa = *V_ARRAYREF(in);
  if (!sa || SafeArrayGetDim(sa) != 1) return NULL;
  LONG lo, hi;
  SafeArrayGetLBound(sa, 1, &lo);
  SafeArrayGetUBound(sa, 1, &hi);
  if (FAILED(SafeArrayAccessData(sa, (void **)data))) return NULL;
  *count = hi - lo + 1;
  return sa;
}

static HRESULT byte_array(const BYTE *data, ULONG count, VARIANT *out) {
  SAFEARRAY *sa = SafeArrayCreateVector(VT_UI1, 0, count);
  BYTE *p;
  if (!sa) return E_OUTOFMEMORY;
  if (count && SUCCEEDED(SafeArrayAccessData(sa, (void **)&p))) {
    memcpy(p, data, count);
    SafeArrayUnaccessData(sa);
  }
  VariantInit(out);
  V_VT(out) = VT_ARRAY | VT_UI1;
  V_ARRAY(out) = sa;
  return S_OK;
}

static HRESULT WINAPI sb_Read(ISpeechBaseStream *iface, VARIANT *buffer, LONG bytes, LONG *read) {
  Stream *s = from_sb(iface);
  if (!buffer || !read || bytes < 0) return E_INVALIDARG;
  BYTE *tmp = mem_alloc((SIZE_T)bytes);
  if (!tmp) return E_OUTOFMEMORY;
  ULONG got = 0;
  HRESULT hr = stream_read(s, tmp, (ULONG)bytes, &got);
  if (SUCCEEDED(hr)) {
    VariantClear(buffer);
    hr = byte_array(tmp, got, buffer);
  }
  mem_free(tmp);
  *read = (LONG)got;
  return hr;
}
static HRESULT WINAPI sb_Write(ISpeechBaseStream *iface, VARIANT buffer, LONG *written) {
  BYTE *data;
  LONG count = 0;
  if (!written) return E_POINTER;
  SAFEARRAY *sa = bytes_of(&buffer, &data, &count);
  if (!sa) return E_INVALIDARG;
  ULONG put = 0;
  HRESULT hr = stream_write(from_sb(iface), data, (ULONG)count, &put);
  SafeArrayUnaccessData(sa);
  *written = (LONG)put;
  return hr;
}
static HRESULT position_variant(ULONGLONG pos, VARIANT *out) {
  VariantInit(out);
  if (pos <= 0x7fffffff) {
    V_VT(out) = VT_I4;
    V_I4(out) = (LONG)pos;
  } else {
    V_VT(out) = VT_R8;
    V_R8(out) = (double)pos;
  }
  return S_OK;
}
static HRESULT WINAPI sb_Seek(ISpeechBaseStream *iface, VARIANT position, SpeechStreamSeekPositionType origin,
                              VARIANT *newpos) {
  VARIANT v;
  VariantInit(&v);
  HRESULT hr = VariantChangeType(&v, &position, 0, VT_R8);
  if (FAILED(hr)) return hr;
  ULONGLONG np = 0;
  hr = stream_seek(from_sb(iface), (LONGLONG)V_R8(&v), (DWORD)origin, &np);
  if (SUCCEEDED(hr) && newpos) position_variant(np, newpos);
  return hr;
}

static HRESULT WINAPI ms_SetData(ISpeechMemoryStream *iface, VARIANT data) {
  Stream *s = from_sb((ISpeechBaseStream *)iface);
  BYTE *bytes;
  LONG count = 0;
  SAFEARRAY *sa = bytes_of(&data, &bytes, &count);
  if (!sa) return E_INVALIDARG;
  EnterCriticalSection(&s->cs);
  HRESULT hr = S_OK;
  BYTE *copy = mem_alloc((SIZE_T)count);
  if (!copy) hr = E_OUTOFMEMORY;
  else {
    memcpy(copy, bytes, (size_t)count);
    mem_free(s->data);
    s->data = copy;
    s->size = s->room = (SIZE_T)count;
    s->pos = 0;
  }
  LeaveCriticalSection(&s->cs);
  SafeArrayUnaccessData(sa);
  return hr;
}
static HRESULT WINAPI ms_GetData(ISpeechMemoryStream *iface, VARIANT *data) {
  Stream *s = from_sb((ISpeechBaseStream *)iface);
  if (!data) return E_POINTER;
  EnterCriticalSection(&s->cs);
  HRESULT hr = byte_array(s->data, (ULONG)s->size, data);
  LeaveCriticalSection(&s->cs);
  return hr;
}
static HRESULT WINAPI fs_Open(ISpeechFileStream *iface, BSTR name, SpeechStreamFileMode mode, VARIANT_BOOL events) {
  Stream *s = from_sb((ISpeechBaseStream *)iface);
  (void)events;
  EnterCriticalSection(&s->cs);
  HRESULT hr = open_file(s, name, (SPFILEMODE)mode);
  LeaveCriticalSection(&s->cs);
  return hr;
}
static HRESULT WINAPI fs_Close(ISpeechFileStream *iface) {
  return sp_Close(&from_sb((ISpeechBaseStream *)iface)->ISpStream_iface);
}

#define BASE_METHODS(type)                                                                                     \
  (void *)sb_QueryInterface, (void *)sb_AddRef, (void *)sb_Release, (void *)sb_GetTypeInfoCount,               \
      (void *)sb_GetTypeInfo, (void *)sb_GetIDsOfNames, (void *)sb_Invoke, (void *)sb_get_Format,              \
      (void *)sb_putref_Format, (void *)sb_Read, (void *)sb_Write, (void *)sb_Seek
static const ISpeechMemoryStreamVtbl ms_vtbl = {BASE_METHODS(ISpeechMemoryStream), ms_SetData, ms_GetData};
static const ISpeechFileStreamVtbl fs_vtbl = {BASE_METHODS(ISpeechFileStream), fs_Open, fs_Close};

static HRESULT stream_create(bool is_file, REFIID riid, void **out) {
  Stream *s = mem_zalloc(sizeof *s);
  if (!s) return E_OUTOFMEMORY;
  s->ISpStream_iface.lpVtbl = (ISpStreamVtbl *)&sp_vtbl;
  s->ISpeechBaseStream_iface.lpVtbl = is_file ? (ISpeechBaseStreamVtbl *)&fs_vtbl : (ISpeechBaseStreamVtbl *)&ms_vtbl;
  s->ref = 1;
  s->is_file = s->file_class = is_file;
  InitializeCriticalSection(&s->cs);
  s->format.lock = &s->cs;
  s->format.id = SPDFID_WaveFormatEx_;
  s->format.wfx = default_wfx;
  CoCreateFreeThreadedMarshaler((IUnknown *)&s->ISpStream_iface, &s->ftm);
  module_lock();
  HRESULT hr = sp_QueryInterface(&s->ISpStream_iface, riid, out);
  sp_Release(&s->ISpStream_iface);
  return hr;
}

HRESULT memory_stream_create(REFIID riid, void **out) { return stream_create(false, riid, out); }
HRESULT file_stream_create(REFIID riid, void **out) { return stream_create(true, riid, out); }

// ---- the default output, as automation sees it ----
// SpVoice.AudioOutputStream, while speech goes to the speakers, is SAPI's audio device (an SpMMAudioOut), not
// Nothing. Engines read its Format to learn what to render (NVGT's older speech code reads
// AudioOutputStream.Format.GetWaveFormatEx() without checking, and crashes on Nothing). Only the format is real:
// nothing is played through it, and handing it back to the voice means the default output again.
// Wine's SpeechLib has no ISpeechAudio, so automation reaches it as an ISpeechBaseStream (Format, Read, Write, Seek);
// the ISpeechAudio members are there for callers that bind to the vtable.

typedef struct {
  ISpeechAudio ISpeechAudio_iface;
  LONG ref;
  CRITICAL_SECTION cs;
  FormatSlot format;
  LONG volume, notify_size;
} DefaultOutput;

static const ISpeechAudioVtbl do_vtbl;
static DefaultOutput *from_do(ISpeechAudio *iface) { return (DefaultOutput *)iface; }
static HRESULT WINAPI do_QueryInterface(ISpeechAudio *iface, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_ISpeechBaseStream) ||
      IsEqualIID(riid, &IID_ISpeechAudio)) {
    *out = iface;
    InterlockedIncrement(&from_do(iface)->ref);
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI do_AddRef(ISpeechAudio *iface) { return InterlockedIncrement(&from_do(iface)->ref); }
static ULONG WINAPI do_Release(ISpeechAudio *iface) {
  DefaultOutput *d = from_do(iface);
  LONG r = InterlockedDecrement(&d->ref);
  if (!r) {
    DeleteCriticalSection(&d->cs);
    mem_free(d);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI do_GetTypeInfoCount(ISpeechAudio *iface, UINT *n) {
  (void)iface;
  *n = 1;
  return S_OK;
}
static HRESULT WINAPI do_GetTypeInfo(ISpeechAudio *iface, UINT i, LCID lcid, ITypeInfo **ti) {
  (void)iface;
  (void)lcid;
  return disp_GetTypeInfo(&IID_ISpeechBaseStream, i, ti);
}
static HRESULT WINAPI do_GetIDsOfNames(ISpeechAudio *iface, REFIID riid, LPOLESTR *names, UINT n, LCID lcid,
                                       DISPID *ids) {
  (void)iface;
  (void)riid;
  (void)lcid;
  return disp_GetIDsOfNames(&IID_ISpeechBaseStream, names, n, ids);
}
static HRESULT WINAPI do_Invoke(ISpeechAudio *iface, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *p,
                                VARIANT *r, EXCEPINFO *e, UINT *a) {
  (void)riid;
  (void)lcid;
  return disp_Invoke(&IID_ISpeechBaseStream, iface, id, flags, p, r, e, a);
}
static HRESULT WINAPI do_get_Format(ISpeechAudio *iface, ISpeechAudioFormat **out) {
  return audio_format_create((IUnknown *)iface, &from_do(iface)->format, out);
}
static HRESULT WINAPI do_putref_Format(ISpeechAudio *iface, ISpeechAudioFormat *format) {
  return format_from(format, &from_do(iface)->format);
}
static HRESULT WINAPI do_Read(ISpeechAudio *iface, VARIANT *buffer, LONG bytes, LONG *read) {
  (void)iface;
  (void)buffer;
  (void)bytes;
  if (read) *read = 0;
  return E_NOTIMPL;
}
static HRESULT WINAPI do_Write(ISpeechAudio *iface, VARIANT buffer, LONG *written) {
  (void)iface;
  (void)buffer;
  if (written) *written = 0;
  return E_NOTIMPL;
}
static HRESULT WINAPI do_Seek(ISpeechAudio *iface, VARIANT position, SpeechStreamSeekPositionType origin,
                              VARIANT *now) {
  (void)iface;
  (void)position;
  (void)origin;
  (void)now;
  return E_NOTIMPL;
}
static HRESULT WINAPI do_get_Status(ISpeechAudio *iface, ISpeechAudioStatus **status) {
  (void)iface;
  if (status) *status = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI do_get_BufferInfo(ISpeechAudio *iface, ISpeechAudioBufferInfo **info) {
  (void)iface;
  if (info) *info = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI do_get_Volume(ISpeechAudio *iface, LONG *volume) {
  if (!volume) return E_POINTER;
  *volume = from_do(iface)->volume;
  return S_OK;
}
static HRESULT WINAPI do_put_Volume(ISpeechAudio *iface, LONG volume) {
  if (volume < 0 || volume > 10000) return E_INVALIDARG;
  from_do(iface)->volume = volume;
  return S_OK;
}
static HRESULT WINAPI do_get_BufferNotifySize(ISpeechAudio *iface, LONG *size) {
  if (!size) return E_POINTER;
  *size = from_do(iface)->notify_size;
  return S_OK;
}
static HRESULT WINAPI do_put_BufferNotifySize(ISpeechAudio *iface, LONG size) {
  from_do(iface)->notify_size = size;
  return S_OK;
}
static HRESULT WINAPI do_get_EventHandle(ISpeechAudio *iface, LONG *handle) {
  (void)iface;
  if (handle) *handle = 0;
  return E_NOTIMPL;
}
static HRESULT WINAPI do_SetState(ISpeechAudio *iface, SpeechAudioState state) {
  (void)iface;
  (void)state;
  return S_OK;
}
static const ISpeechAudioVtbl do_vtbl = {
    do_QueryInterface, do_AddRef, do_Release, do_GetTypeInfoCount, do_GetTypeInfo, do_GetIDsOfNames, do_Invoke,
    do_get_Format, do_putref_Format, do_Read, do_Write, do_Seek, do_get_Status, do_get_BufferInfo,
    do_get_Format, // DefaultFormat: the device's format
    do_get_Volume, do_put_Volume, do_get_BufferNotifySize, do_put_BufferNotifySize, do_get_EventHandle, do_SetState,
};

HRESULT default_output_create(const WAVEFORMATEX *wfx, ISpeechBaseStream **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  DefaultOutput *d = mem_zalloc(sizeof *d);
  if (!d) return E_OUTOFMEMORY;
  d->ISpeechAudio_iface.lpVtbl = (ISpeechAudioVtbl *)&do_vtbl;
  d->ref = 1;
  InitializeCriticalSection(&d->cs);
  d->format.lock = &d->cs;
  d->format.id = SPDFID_WaveFormatEx_;
  d->format.wfx = wfx ? *wfx : default_wfx;
  d->volume = 10000;
  module_lock();
  *out = (ISpeechBaseStream *)&d->ISpeechAudio_iface;
  return S_OK;
}

bool is_default_output(IUnknown *any) {
  ISpeechAudio *audio = NULL;
  if (!any || FAILED(IUnknown_QueryInterface(any, &IID_ISpeechAudio, (void **)&audio))) return false;
  bool ours = audio->lpVtbl == &do_vtbl;
  ISpeechAudio_Release(audio);
  return ours;
}
