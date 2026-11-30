/* OneCore speech the way gdaccess (Grim Dawn) uses it, through the WinRT ABI: the installed voices and the default
   one, two synthesizers, a voice chosen by a word in its name for each, SynthesizeTextToStreamAsync, and the WAV
   read back with a DataReader (CLAUDE.md, OneCore). Prints PASS or FAIL for each step.
   Usage: onecore_check.exe [word for the first voice, default Mark] [word for the second, default Zira] */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <roapi.h>
#include <winstring.h>
#include <activation.h>
#include <asyncinfo.h>
#include <windows.media.speechsynthesis.h>
#include <windows.storage.streams.h>
#include <stdio.h>
#include <wchar.h>

typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer ISynth;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic IVoicesStatic;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation IVoiceInfo;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesisStream ISynthStream;
typedef __FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation IVoiceVector;
typedef __FIAsyncOperation_1_Windows__CMedia__CSpeechSynthesis__CSpeechSynthesisStream IStreamOp;
typedef __FIAsyncOperation_1_UINT32 IUintOp;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream IRAStream;
typedef __x_ABI_CWindows_CStorage_CStreams_CIInputStream IInStream;

/* IDataReaderFactory and the part of IDataReader this uses (not in mingw-w64's headers). */
DEFINE_GUID(IID_IDataReaderFactory_, 0xd7527847, 0x57da, 0x4e15, 0x91, 0x4c, 0x06, 0x80, 0x66, 0x99, 0xa0, 0x98);
typedef struct Reader Reader;
typedef struct {
  void *qi, *addref;
  ULONG(STDMETHODCALLTYPE *Release)(Reader *);
  void *iids, *name, *trust;
  HRESULT(STDMETHODCALLTYPE *get_UnconsumedBufferLength)(Reader *, UINT32 *);
  void *enc_get, *enc_put, *order_get, *order_put, *opt_get, *opt_put, *read_byte;
  HRESULT(STDMETHODCALLTYPE *ReadBytes)(Reader *, UINT32, BYTE *);
  void *read_buffer, *read_boolean, *read_guid, *read_int16, *read_int32, *read_int64, *read_uint16;
  HRESULT(STDMETHODCALLTYPE *ReadUInt32)(Reader *, UINT32 *);
  void *read_uint64, *read_single, *read_double, *read_string, *read_datetime, *read_timespan;
  HRESULT(STDMETHODCALLTYPE *LoadAsync)(Reader *, UINT32, IUintOp **);
} ReaderVtbl;
struct Reader { const ReaderVtbl *lpVtbl; };
typedef struct ReaderFactory ReaderFactory;
typedef struct {
  void *qi, *addref;
  ULONG(STDMETHODCALLTYPE *Release)(ReaderFactory *);
  void *iids, *name, *trust;
  HRESULT(STDMETHODCALLTYPE *CreateDataReader)(ReaderFactory *, IInStream *, Reader **);
} ReaderFactoryVtbl;
struct ReaderFactory { const ReaderFactoryVtbl *lpVtbl; };

static int failures;
static void check(int ok, const char *what, HRESULT hr) {
  printf("%s %s (%#lx)\n", ok ? "PASS" : "FAIL", what, hr);
  if (!ok) failures++;
}

static HSTRING hs(const WCHAR *s) {
  HSTRING h = NULL;
  WindowsCreateString(s, (UINT32)wcslen(s), &h);
  return h;
}

static void print_name(const char *label, IVoiceInfo *v) {
  HSTRING name = NULL, id = NULL, lang = NULL;
  __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_get_DisplayName(v, &name);
  __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_get_Id(v, &id);
  __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_get_Language(v, &lang);
  printf("  %s%ls (%ls) %ls\n", label, WindowsGetStringRawBuffer(name, NULL), WindowsGetStringRawBuffer(lang, NULL),
         WindowsGetStringRawBuffer(id, NULL));
  WindowsDeleteString(name);
  WindowsDeleteString(id);
  WindowsDeleteString(lang);
}

/* What C++/WinRT's .get() does: the status first, and the result once it is complete. */
static HRESULT wait_status(IUnknown *op) {
  IAsyncInfo *info = NULL;
  AsyncStatus status = Started;
  HRESULT hr = IUnknown_QueryInterface(op, &IID_IAsyncInfo, (void **)&info);
  for (int i = 0; SUCCEEDED(hr) && i < 3000; ++i) {
    hr = IAsyncInfo_get_Status(info, &status);
    if (status != Started) break;
    Sleep(10);
  }
  if (info) IAsyncInfo_Release(info);
  return SUCCEEDED(hr) && status != Completed ? E_FAIL : hr;
}

/* A completed handler that fails: the operation's Completed setter must not pass that on. */
typedef struct { __FIAsyncOperationCompletedHandler_1_UINT32 iface; LONG calls; } FailingHandler;
static HRESULT STDMETHODCALLTYPE fh_qi(__FIAsyncOperationCompletedHandler_1_UINT32 *h, REFIID r, void **o) {
  if (IsEqualIID(r, &IID_IUnknown) || IsEqualIID(r, &IID___FIAsyncOperationCompletedHandler_1_UINT32)) { *o = h; return S_OK; }
  *o = NULL;
  return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE fh_addref(__FIAsyncOperationCompletedHandler_1_UINT32 *h) { (void)h; return 2; }
static ULONG STDMETHODCALLTYPE fh_release(__FIAsyncOperationCompletedHandler_1_UINT32 *h) { (void)h; return 1; }
static HRESULT STDMETHODCALLTYPE fh_invoke(__FIAsyncOperationCompletedHandler_1_UINT32 *h, IUintOp *op, AsyncStatus st) {
  (void)op; (void)st;
  InterlockedIncrement(&((FailingHandler *)h)->calls);
  return E_FAIL;
}
static __FIAsyncOperationCompletedHandler_1_UINT32Vtbl fh_vtbl = {fh_qi, fh_addref, fh_release, fh_invoke};

/* The other ways to read a speech stream: a DataReader over the stream itself (big-endian by default, as on
   Windows), and IInputStream::ReadAsync into a Windows Buffer. */
static void other_reads(ISynthStream *stream) {
  IInStream *in = NULL;
  ReaderFactory *factory = NULL;
  Reader *reader = NULL;
  IUintOp *load = NULL;
  UINT32 loaded = 0, riff = 0;
  HSTRING cls = hs(L"Windows.Storage.Streams.DataReader");
  HRESULT hr = __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesisStream_QueryInterface(
      stream, &IID___x_ABI_CWindows_CStorage_CStreams_CIInputStream, (void **)&in);
  check(SUCCEEDED(hr), "the stream is an IInputStream", hr);
  if (SUCCEEDED(hr)) hr = RoGetActivationFactory(cls, &IID_IDataReaderFactory_, (void **)&factory);
  WindowsDeleteString(cls);
  if (SUCCEEDED(hr)) hr = factory->lpVtbl->CreateDataReader(factory, in, &reader);
  if (SUCCEEDED(hr)) hr = reader->lpVtbl->LoadAsync(reader, 4, &load);
  if (SUCCEEDED(hr)) {
    FailingHandler h = {{&fh_vtbl}, 0};
    HRESULT set = __FIAsyncOperation_1_UINT32_put_Completed(load, &h.iface);
    check(set == S_OK && h.calls == 1, "a failing Completed handler runs, and the setter still succeeds", set);
    hr = __FIAsyncOperation_1_UINT32_GetResults(load, &loaded);
  }
  if (SUCCEEDED(hr)) hr = reader->lpVtbl->ReadUInt32(reader, &riff);
  check(SUCCEEDED(hr) && loaded == 4 && riff == 0x52494646, "DataReader over the stream itself, big-endian: RIFF", hr);
  if (load) __FIAsyncOperation_1_UINT32_Release(load);
  if (reader) reader->lpVtbl->Release(reader);
  if (factory) factory->lpVtbl->Release(factory);

  /* ReadAsync continues from where the reader left the stream's own position. */
  __x_ABI_CWindows_CStorage_CStreams_CIBufferFactory *bf = NULL;
  __x_ABI_CWindows_CStorage_CStreams_CIBuffer *buf = NULL, *got = NULL;
  __FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIBuffer_UINT32 *op = NULL;
  UINT32 length = 0;
  cls = hs(L"Windows.Storage.Streams.Buffer");
  hr = in ? RoGetActivationFactory(cls, &IID___x_ABI_CWindows_CStorage_CStreams_CIBufferFactory, (void **)&bf) : E_FAIL;
  WindowsDeleteString(cls);
  if (SUCCEEDED(hr)) hr = __x_ABI_CWindows_CStorage_CStreams_CIBufferFactory_Create(bf, 8, &buf);
  if (SUCCEEDED(hr)) hr = __x_ABI_CWindows_CStorage_CStreams_CIInputStream_ReadAsync(in, buf, 8, InputStreamOptions_None, &op);
  if (SUCCEEDED(hr)) hr = wait_status((IUnknown *)op);
  if (SUCCEEDED(hr)) hr = __FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIBuffer_UINT32_GetResults(op, &got);
  if (SUCCEEDED(hr)) hr = __x_ABI_CWindows_CStorage_CStreams_CIBuffer_get_Length(got, &length);
  check(SUCCEEDED(hr) && length == 8, "IInputStream::ReadAsync into a Windows Buffer", hr);
  if (got) __x_ABI_CWindows_CStorage_CStreams_CIBuffer_Release(got);
  if (op) __FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIBuffer_UINT32_Release(op);
  if (buf) __x_ABI_CWindows_CStorage_CStreams_CIBuffer_Release(buf);
  if (bf) __x_ABI_CWindows_CStorage_CStreams_CIBufferFactory_Release(bf);
  if (in) __x_ABI_CWindows_CStorage_CStreams_CIInputStream_Release(in);
}

/* Render text with the voice whose name has word in it, and read the WAV back. */
static void render(IVoicesStatic *voices, ISynth *synth, const WCHAR *word, const WCHAR *text) {
  IVoiceVector *all = NULL;
  UINT32 n = 0;
  IVoiceInfo *chosen = NULL;
  __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic_get_AllVoices(voices, &all);
  __FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation_get_Size(all, &n);
  for (UINT32 i = 0; i < n && !chosen; ++i) {
    IVoiceInfo *v = NULL;
    HSTRING name = NULL;
    __FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation_GetAt(all, i, &v);
    __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_get_DisplayName(v, &name);
    if (wcsstr(WindowsGetStringRawBuffer(name, NULL), word)) chosen = v;
    else __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_Release(v);
    WindowsDeleteString(name);
  }
  __FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation_Release(all);
  char label[128];
  snprintf(label, sizeof label, "a voice named with \"%ls\"", word);
  check(chosen != NULL, label, S_OK);
  if (!chosen) return;
  HRESULT hr = __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer_put_Voice(synth, chosen);
  check(SUCCEEDED(hr), "put_Voice", hr);
  __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_Release(chosen);

  IStreamOp *op = NULL;
  ISynthStream *stream = NULL;
  IRAStream *ra = NULL;
  IInStream *in = NULL;
  HSTRING h = hs(text);
  DWORD t = GetTickCount();
  hr = __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer_SynthesizeTextToStreamAsync(synth, h, &op);
  WindowsDeleteString(h);
  if (SUCCEEDED(hr)) hr = wait_status((IUnknown *)op);
  if (SUCCEEDED(hr)) hr = __FIAsyncOperation_1_Windows__CMedia__CSpeechSynthesis__CSpeechSynthesisStream_GetResults(op, &stream);
  check(SUCCEEDED(hr) && stream, "SynthesizeTextToStreamAsync", hr);
  if (op) __FIAsyncOperation_1_Windows__CMedia__CSpeechSynthesis__CSpeechSynthesisStream_Release(op);
  if (!stream) return;
  UINT64 size = 0;
  hr = __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesisStream_QueryInterface(
      stream, &IID___x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream, (void **)&ra);
  if (SUCCEEDED(hr)) hr = __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream_get_Size(ra, &size);
  if (SUCCEEDED(hr)) hr = __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream_GetInputStreamAt(ra, 0, &in);
  check(SUCCEEDED(hr) && in && size > 44, "the stream's size and an input stream at 0", hr);

  ReaderFactory *factory = NULL;
  Reader *reader = NULL;
  IUintOp *load = NULL;
  UINT32 loaded = 0;
  BYTE *wav = NULL;
  HSTRING cls = hs(L"Windows.Storage.Streams.DataReader");
  hr = in ? RoGetActivationFactory(cls, &IID_IDataReaderFactory_, (void **)&factory) : E_FAIL;
  WindowsDeleteString(cls);
  if (SUCCEEDED(hr)) hr = factory->lpVtbl->CreateDataReader(factory, in, &reader);
  if (SUCCEEDED(hr)) hr = reader->lpVtbl->LoadAsync(reader, (UINT32)size, &load);
  if (SUCCEEDED(hr)) hr = wait_status((IUnknown *)load);
  if (SUCCEEDED(hr)) hr = __FIAsyncOperation_1_UINT32_GetResults(load, &loaded);
  if (SUCCEEDED(hr) && loaded == size && (wav = malloc((size_t)size)))
    hr = reader->lpVtbl->ReadBytes(reader, (UINT32)size, wav);
  int ok = SUCCEEDED(hr) && wav && loaded == size && !memcmp(wav, "RIFF", 4) && !memcmp(wav + 8, "WAVE", 4);
  check(ok, "DataReader: LoadAsync and ReadBytes give a WAV file", hr);
  if (ok) {
    DWORD rate = *(DWORD *)(wav + 24), data = *(DWORD *)(wav + 40);
    WORD bits = *(WORD *)(wav + 34), ch = *(WORD *)(wav + 22);
    printf("  %lu Hz, %u-bit, %u channel(s), %.2f s of speech, in %lu ms\n", rate, bits, ch,
           data / (double)(rate * ch * bits / 8), GetTickCount() - t);
    check(data > 0, "the speech has samples", S_OK);
  }
  free(wav);
  other_reads(stream);
  if (load) __FIAsyncOperation_1_UINT32_Release(load);
  if (reader) reader->lpVtbl->Release(reader);
  if (factory) factory->lpVtbl->Release(factory);
  if (in) __x_ABI_CWindows_CStorage_CStreams_CIInputStream_Release(in);
  if (ra) __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream_Release(ra);
  __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesisStream_Release(stream);
}

int wmain(int argc, WCHAR **argv) {
  const WCHAR *first = argc > 1 ? argv[1] : L"Mark", *second = argc > 2 ? argv[2] : L"Zira";
  HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
  check(SUCCEEDED(hr), "RoInitialize", hr);
  HSTRING cls = hs(L"Windows.Media.SpeechSynthesis.SpeechSynthesizer");
  IVoicesStatic *voices = NULL;
  hr = RoGetActivationFactory(cls, &IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic, (void **)&voices);
  check(SUCCEEDED(hr), "the SpeechSynthesizer factory, as IInstalledVoicesStatic", hr);
  if (FAILED(hr)) return 1;
  IVoiceVector *all = NULL;
  UINT32 n = 0;
  hr = __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic_get_AllVoices(voices, &all);
  if (SUCCEEDED(hr)) hr = __FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation_get_Size(all, &n);
  check(SUCCEEDED(hr) && n > 0, "AllVoices is not empty", hr);
  for (UINT32 i = 0; i < n; ++i) {
    IVoiceInfo *v = NULL;
    if (SUCCEEDED(__FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation_GetAt(all, i, &v))) {
      print_name("", v);
      __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_Release(v);
    }
  }
  if (all) __FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation_Release(all);
  IVoiceInfo *def = NULL;
  hr = __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic_get_DefaultVoice(voices, &def);
  check(SUCCEEDED(hr) && def, "DefaultVoice", hr);
  if (def) {
    print_name("default: ", def);
    __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_Release(def);
  }
  ISynth *synth[2] = {NULL, NULL};
  for (int i = 0; i < 2; ++i) {
    IInspectable *obj = NULL;
    hr = RoActivateInstance(cls, &obj);
    if (SUCCEEDED(hr))
      hr = IInspectable_QueryInterface(obj, &IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer, (void **)&synth[i]);
    if (obj) IInspectable_Release(obj);
    check(SUCCEEDED(hr), "a SpeechSynthesizer", hr);
    IVoiceInfo *v = NULL;
    if (synth[i] && SUCCEEDED(__x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer_get_Voice(synth[i], &v)) && v) {
      print_name("its voice: ", v);
      __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation_Release(v);
    }
  }
  WindowsDeleteString(cls);
  if (synth[0]) render(voices, synth[0], first, L"The bandit is weakened. Critical hit for 240 damage.");
  if (synth[1]) render(voices, synth[1], second, L"Your health is low. Drink a potion.");
  for (int i = 0; i < 2; ++i)
    if (synth[i]) __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer_Release(synth[i]);
  __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic_Release(voices);
  printf("%d failures\n", failures);
  RoUninitialize();
  return failures != 0;
}
