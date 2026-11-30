// OneCore speech (Windows.Media.SpeechSynthesis), in place of Wine's, whose voice list is empty and whose voice
// renders nothing (CLAUDE.md, OneCore). It is the smallest part of the WinRT surface that programs rendering
// speech to audio use, gdaccess first:
// - SpeechSynthesizer: activation, the voice (get and put), SynthesizeTextToStreamAsync and
//   SynthesizeSsmlToStreamAsync, Close; and on its factory AllVoices and DefaultVoice.
// - VoiceInformation for each voice. The voices are SAPI's voice tokens, the ones `sommelier bottle` registers
//   (Sommelier, Microsoft David, Zira and Mark), so one list serves both; each renders with the Mac voice
//   voices.txt gives its name, as for SAPI.
// - SpeechSynthesisStream: a WAV file in memory (16-bit mono, 22.05 kHz), read as an IInputStream itself or
//   through GetInputStreamAt, with ReadAsync or a DataReader.
// - DataReader, which Wine does not have, over those streams only: LoadAsync, ReadBytes and the other reads,
//   big-endian until told otherwise, as on Windows.
// Work is done when it is asked for: an asynchronous operation is complete by the time it is returned, so a
// caller's .get() or Completed handler finds the result at once.
//
// Wine finds the classes through HKLM\Software\Microsoft\WindowsRuntime\ActivatableClassId\<class>\DllPath, which
// DllRegisterServer points at this DLL (main.c).
#include <initguid.h>
#include "sapi_private.h"
#include <roapi.h>
#include <activation.h>
#include <asyncinfo.h>
#include <windows.media.speechsynthesis.h>
#include <windows.storage.streams.h>

typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer ISynth;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizerVtbl ISynthVtbl;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic IVoicesStatic;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStaticVtbl IVoicesStaticVtbl;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation IVoiceInfo;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformationVtbl IVoiceInfoVtbl;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CVoiceGender VoiceGenderT;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesisStream ISynthStream;
typedef __x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesisStreamVtbl ISynthStreamVtbl;
typedef __FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation IVoiceVector;
typedef __FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformationVtbl IVoiceVectorVtbl;
typedef __FIIterable_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation IVoiceIterable;
typedef __FIIterable_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformationVtbl IVoiceIterableVtbl;
typedef __FIIterator_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation IVoiceIterator;
typedef __FIIterator_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformationVtbl IVoiceIteratorVtbl;
typedef __FIAsyncOperation_1_Windows__CMedia__CSpeechSynthesis__CSpeechSynthesisStream IStreamOp;
typedef __FIAsyncOperation_1_Windows__CMedia__CSpeechSynthesis__CSpeechSynthesisStreamVtbl IStreamOpVtbl;
typedef __FIAsyncOperationCompletedHandler_1_Windows__CMedia__CSpeechSynthesis__CSpeechSynthesisStream IStreamOpHandler;
typedef __FIAsyncOperation_1_UINT32 IUintOp;
typedef __FIAsyncOperation_1_UINT32Vtbl IUintOpVtbl;
typedef __FIAsyncOperationCompletedHandler_1_UINT32 IUintOpHandler;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream IRAStream;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamVtbl IRAStreamVtbl;
typedef __x_ABI_CWindows_CStorage_CStreams_CIInputStream IInStream;
typedef __x_ABI_CWindows_CStorage_CStreams_CIInputStreamVtbl IInStreamVtbl;
typedef __x_ABI_CWindows_CStorage_CStreams_CIOutputStream IOutStream;
typedef __x_ABI_CWindows_CStorage_CStreams_CIOutputStreamVtbl IOutStreamVtbl;
typedef __FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIBuffer_UINT32 IBufferOp;
typedef __FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIBuffer_UINT32Vtbl IBufferOpVtbl;
typedef __FIAsyncOperationWithProgressCompletedHandler_2_Windows__CStorage__CStreams__CIBuffer_UINT32 IBufferOpHandler;
typedef __FIAsyncOperationProgressHandler_2_Windows__CStorage__CStreams__CIBuffer_UINT32 IBufferOpProgress;
typedef __x_ABI_CWindows_CStorage_CStreams_CIContentTypeProvider IContentType;
typedef __x_ABI_CWindows_CStorage_CStreams_CIContentTypeProviderVtbl IContentTypeVtbl;
typedef __x_ABI_CWindows_CStorage_CStreams_CIBuffer IBufferT;
typedef __x_ABI_CWindows_CFoundation_CIClosable IClosableT;
typedef __x_ABI_CWindows_CFoundation_CIClosableVtbl IClosableVtbl;

#ifndef E_ILLEGAL_METHOD_CALL
#define E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000EL)
#endif
#ifndef E_ILLEGAL_DELEGATE_ASSIGNMENT
#define E_ILLEGAL_DELEGATE_ASSIGNMENT ((HRESULT)0x80000018L)
#endif

static const WCHAR synth_class[] = L"Windows.Media.SpeechSynthesis.SpeechSynthesizer";
static const WCHAR reader_class[] = L"Windows.Storage.Streams.DataReader";

// Windows.Storage.Streams.IDataReader and IDataReaderFactory, which mingw-w64's headers leave out (order and IIDs
// from the Windows metadata, as windows-rs has them).
DEFINE_GUID(IID_IDataReader_, 0xe2b50029, 0xb4c1, 0x4314, 0xa4, 0xb8, 0xfb, 0x81, 0x3a, 0x2f, 0x27, 0x5e);
DEFINE_GUID(IID_IDataReaderFactory_, 0xd7527847, 0x57da, 0x4e15, 0x91, 0x4c, 0x06, 0x80, 0x66, 0x99, 0xa0, 0x98);
DEFINE_GUID(IID_IAgileObject_, 0x94ea2b94, 0xe9cc, 0x49e0, 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90);
// IBufferByteAccess (robuffer.h declares it for C++ only): an IBuffer's bytes.
DEFINE_GUID(IID_IBufferByteAccess_, 0x905a0fef, 0xbc53, 0x11df, 0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda);
typedef struct ByteAccess ByteAccess;
typedef struct {
  HRESULT(STDMETHODCALLTYPE *QueryInterface)(ByteAccess *, REFIID, void **);
  ULONG(STDMETHODCALLTYPE *AddRef)(ByteAccess *);
  ULONG(STDMETHODCALLTYPE *Release)(ByteAccess *);
  HRESULT(STDMETHODCALLTYPE *Buffer)(ByteAccess *, BYTE **);
} ByteAccessVtbl;
struct ByteAccess {
  const ByteAccessVtbl *lpVtbl;
};
// Sommelier's own: a speech stream, or an input stream over one, which its DataReader reads directly.
DEFINE_GUID(IID_SommelierSpeechBytes, 0xb9691de3, 0x635f, 0x4789, 0x9b, 0xc8, 0x3f, 0x26, 0x68, 0xf6, 0xd2, 0xe8);

// ---- HSTRING, bound from combase on first use ----

typedef HRESULT(WINAPI *create_string_t)(const WCHAR *, UINT32, HSTRING *);
typedef HRESULT(WINAPI *delete_string_t)(HSTRING);
typedef const WCHAR *(WINAPI *raw_buffer_t)(HSTRING, UINT32 *);
static create_string_t p_WindowsCreateString;
static delete_string_t p_WindowsDeleteString;
static raw_buffer_t p_WindowsGetStringRawBuffer;
static INIT_ONCE g_hstring_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK bind_hstring(INIT_ONCE *once, void *param, void **context) {
  (void)once;
  (void)param;
  (void)context;
  HMODULE m = LoadLibraryW(L"combase.dll");
  if (!m) return TRUE;
  p_WindowsCreateString = (create_string_t)(void *)GetProcAddress(m, "WindowsCreateString");
  p_WindowsDeleteString = (delete_string_t)(void *)GetProcAddress(m, "WindowsDeleteString");
  p_WindowsGetStringRawBuffer = (raw_buffer_t)(void *)GetProcAddress(m, "WindowsGetStringRawBuffer");
  return TRUE;
}

static HRESULT hstring_make(const WCHAR *s, HSTRING *out) {
  InitOnceExecuteOnce(&g_hstring_once, bind_hstring, NULL, NULL);
  *out = NULL;
  if (!p_WindowsCreateString) return E_FAIL;
  return p_WindowsCreateString(s ? s : L"", (UINT32)wstr_len(s), out);
}

static HRESULT hstring_make_n(const WCHAR *s, UINT32 n, HSTRING *out) {
  InitOnceExecuteOnce(&g_hstring_once, bind_hstring, NULL, NULL);
  *out = NULL;
  if (!p_WindowsCreateString) return E_FAIL;
  return p_WindowsCreateString(s, n, out);
}

// The text of an HSTRING, on the heap.
static WCHAR *hstring_text(HSTRING h) {
  InitOnceExecuteOnce(&g_hstring_once, bind_hstring, NULL, NULL);
  UINT32 n = 0;
  const WCHAR *raw = h && p_WindowsGetStringRawBuffer ? p_WindowsGetStringRawBuffer(h, &n) : NULL;
  return wstr_dup(raw ? raw : L"", raw ? (int)n : 0);
}

static void hstring_free(HSTRING h) {
  if (h && p_WindowsDeleteString) p_WindowsDeleteString(h);
}

// IInspectable's three for an object with one runtime class.
static HRESULT inspectable_iids(const IID *iid, ULONG *count, IID **iids) {
  *iids = CoTaskMemAlloc(sizeof(IID));
  if (!*iids) return E_OUTOFMEMORY;
  **iids = *iid;
  *count = 1;
  return S_OK;
}

// ---- the voices ----

typedef struct {
  IVoiceInfo IVoiceInfo_iface;
  WCHAR *name, *id, *language, *description;
  VoiceGenderT gender;
} Voice1;

static Voice1 *g_voices;
static UINT32 g_voice_count;
static UINT32 g_default_voice;
static INIT_ONCE g_voices_once = INIT_ONCE_STATIC_INIT;

static Voice1 *from_vi(IVoiceInfo *iface) { return (Voice1 *)iface; }

static HRESULT WINAPI vi_QueryInterface(IVoiceInfo *iface, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) ||
      IsEqualIID(riid, &IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation) ||
      IsEqualIID(riid, &IID_IAgileObject_)) {
    *out = iface;
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
// The voices live as long as the process (the DLL stays loaded once they exist).
static ULONG WINAPI vi_AddRef(IVoiceInfo *iface) {
  (void)iface;
  return 2;
}
static ULONG WINAPI vi_Release(IVoiceInfo *iface) {
  (void)iface;
  return 1;
}
static HRESULT WINAPI vi_GetIids(IVoiceInfo *iface, ULONG *count, IID **iids) {
  (void)iface;
  return inspectable_iids(&IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CIVoiceInformation, count, iids);
}
static HRESULT WINAPI vi_GetRuntimeClassName(IVoiceInfo *iface, HSTRING *name) {
  (void)iface;
  return hstring_make(L"Windows.Media.SpeechSynthesis.VoiceInformation", name);
}
static HRESULT WINAPI vi_GetTrustLevel(IVoiceInfo *iface, TrustLevel *level) {
  (void)iface;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI vi_get_DisplayName(IVoiceInfo *iface, HSTRING *v) { return hstring_make(from_vi(iface)->name, v); }
static HRESULT WINAPI vi_get_Id(IVoiceInfo *iface, HSTRING *v) { return hstring_make(from_vi(iface)->id, v); }
static HRESULT WINAPI vi_get_Language(IVoiceInfo *iface, HSTRING *v) { return hstring_make(from_vi(iface)->language, v); }
static HRESULT WINAPI vi_get_Description(IVoiceInfo *iface, HSTRING *v) {
  return hstring_make(from_vi(iface)->description, v);
}
static HRESULT WINAPI vi_get_Gender(IVoiceInfo *iface, VoiceGenderT *v) {
  *v = from_vi(iface)->gender;
  return S_OK;
}
static const IVoiceInfoVtbl vi_vtbl = {
    vi_QueryInterface, vi_AddRef, vi_Release, vi_GetIids, vi_GetRuntimeClassName, vi_GetTrustLevel,
    vi_get_DisplayName, vi_get_Id, vi_get_Language, vi_get_Description, vi_get_Gender,
};

static WCHAR *attribute_or(ISpObjectToken *token, const WCHAR *name, const WCHAR *fallback) {
  WCHAR *v = NULL;
  if (FAILED(token_attribute(token, name, &v)) || !v) {
    CoTaskMemFree(v);
    return wstr_dup(fallback, -1);
  }
  WCHAR *copy = wstr_dup(v, -1);
  CoTaskMemFree(v);
  return copy;
}

// The SAPI voices that have an engine, as OneCore voices. Runs once, on first need, on whatever thread asks.
static BOOL CALLBACK load_voices(INIT_ONCE *once, void *param, void **context) {
  (void)once;
  (void)param;
  (void)context;
  bool uninit = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
  ISpeechObjectTokens *list = NULL;
  LONG n = 0;
  if (SUCCEEDED(category_tokens(SPCAT_VOICES, NULL, NULL, true, &list))) ISpeechObjectTokens_get_Count(list, &n);
  g_voices = n > 0 ? mem_zalloc(sizeof *g_voices * (SIZE_T)n) : NULL;
  ISpObjectToken *def = NULL;
  category_default(SPCAT_VOICES, true, &def);
  WCHAR *def_id = NULL;
  if (def) ISpObjectToken_GetId(def, &def_id);
  for (LONG i = 0; g_voices && i < n; ++i) {
    ISpeechObjectToken *wrapped = NULL;
    ISpObjectToken *token = NULL;
    if (FAILED(ISpeechObjectTokens_Item(list, i, &wrapped)) || !(token = token_unwrap((IUnknown *)wrapped))) {
      if (wrapped) ISpeechObjectToken_Release(wrapped);
      continue;
    }
    Voice1 *v = &g_voices[g_voice_count];
    v->IVoiceInfo_iface.lpVtbl = (IVoiceInfoVtbl *)&vi_vtbl;
    WCHAR *id = NULL, *desc = NULL;
    ISpObjectToken_GetId(token, &id);
    ISpObjectToken_GetStringValue(token, NULL, &desc);
    v->id = wstr_dup(id ? id : L"", -1);
    v->description = wstr_dup(desc ? desc : L"", -1);
    v->name = attribute_or(token, L"Name", v->description);
    WCHAR *gender = attribute_or(token, L"Gender", L"Female");
    v->gender = wstr_ieq(gender, L"Male") ? VoiceGender_Male : VoiceGender_Female;
    mem_free(gender);
    // Language: the first LCID of the attribute ("409;9" and the like), as a locale name.
    WCHAR *lang = attribute_or(token, L"Language", L"409");
    LCID lcid = 0;
    for (const WCHAR *p = lang; *p && *p != L';'; ++p) {
      int d = *p >= L'0' && *p <= L'9' ? *p - L'0' : *p >= L'a' && *p <= L'f' ? *p - L'a' + 10
              : *p >= L'A' && *p <= L'F'                                    ? *p - L'A' + 10
                                                                             : -1;
      if (d < 0) break;
      lcid = lcid * 16 + (LCID)d;
    }
    mem_free(lang);
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    v->language = wstr_dup(lcid && LCIDToLocaleName(lcid, locale, LOCALE_NAME_MAX_LENGTH, 0) ? locale : L"en-US", -1);
    if (def_id && id && wstr_ieq(def_id, id)) g_default_voice = g_voice_count;
    CoTaskMemFree(id);
    CoTaskMemFree(desc);
    ISpObjectToken_Release(token);
    ISpeechObjectToken_Release(wrapped);
    g_voice_count++;
  }
  CoTaskMemFree(def_id);
  if (def) ISpObjectToken_Release(def);
  if (list) ISpeechObjectTokens_Release(list);
  if (uninit) CoUninitialize();
  module_lock();   // for good: the voices are handed out without reference counts
  sapi_log("OneCore: %u voices", g_voice_count);
  return TRUE;
}

static void ensure_voices(void) { InitOnceExecuteOnce(&g_voices_once, load_voices, NULL, NULL); }

// The name the helper renders a voice with: a Sommelier voice's name ("Sommelier" is the Spoken Content voice), or
// a foreign voice object's display name.
static WCHAR *render_name(IVoiceInfo *voice) {
  if (!voice) return wstr_dup(L"", 0);
  HSTRING h = NULL;
  WCHAR *name = SUCCEEDED(voice->lpVtbl->get_DisplayName(voice, &h)) ? hstring_text(h) : wstr_dup(L"", 0);
  hstring_free(h);
  if (name && wstr_ieq(name, L"Sommelier")) name[0] = 0;
  return name;
}

// ---- the voice list (IVectorView, IIterable, IIterator) ----

typedef struct {
  IVoiceVector IVoiceVector_iface;
  IVoiceIterable IVoiceIterable_iface;
} VoiceList;

typedef struct {
  IVoiceIterator IVoiceIterator_iface;
  LONG ref;
  UINT32 at;
} VoiceIter;

static VoiceList g_list;

static HRESULT WINAPI vv_QueryInterface(IVoiceVector *iface, REFIID riid, void **out) {
  (void)iface;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) ||
      IsEqualIID(riid, &IID___FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation) ||
      IsEqualIID(riid, &IID_IAgileObject_))
    *out = &g_list.IVoiceVector_iface;
  else if (IsEqualIID(riid, &IID___FIIterable_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation))
    *out = &g_list.IVoiceIterable_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  return S_OK;
}
static ULONG WINAPI vv_AddRef(IVoiceVector *iface) {
  (void)iface;
  return 2;
}
static ULONG WINAPI vv_Release(IVoiceVector *iface) {
  (void)iface;
  return 1;
}
static HRESULT WINAPI vv_GetIids(IVoiceVector *iface, ULONG *count, IID **iids) {
  (void)iface;
  return inspectable_iids(&IID___FIVectorView_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation, count, iids);
}
static HRESULT WINAPI vv_GetRuntimeClassName(IVoiceVector *iface, HSTRING *name) {
  (void)iface;
  return hstring_make(L"Windows.Foundation.Collections.IVectorView`1<Windows.Media.SpeechSynthesis.VoiceInformation>",
                      name);
}
static HRESULT WINAPI vv_GetTrustLevel(IVoiceVector *iface, TrustLevel *level) {
  (void)iface;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI vv_GetAt(IVoiceVector *iface, UINT32 index, IVoiceInfo **value) {
  (void)iface;
  if (!value) return E_POINTER;
  *value = NULL;
  if (index >= g_voice_count) return E_BOUNDS;
  *value = &g_voices[index].IVoiceInfo_iface;
  return S_OK;
}
static HRESULT WINAPI vv_get_Size(IVoiceVector *iface, UINT32 *value) {
  (void)iface;
  if (!value) return E_POINTER;
  *value = g_voice_count;
  return S_OK;
}
static HRESULT WINAPI vv_IndexOf(IVoiceVector *iface, IVoiceInfo *element, UINT32 *index, BOOLEAN *found) {
  (void)iface;
  *found = FALSE;
  *index = 0;
  for (UINT32 i = 0; i < g_voice_count; ++i)
    if (element == &g_voices[i].IVoiceInfo_iface) {
      *index = i;
      *found = TRUE;
      break;
    }
  return S_OK;
}
static HRESULT WINAPI vv_GetMany(IVoiceVector *iface, UINT32 start, UINT32 size, IVoiceInfo **items, UINT32 *got) {
  (void)iface;
  UINT32 n = 0;
  for (UINT32 i = start; i < g_voice_count && n < size; ++i) items[n++] = &g_voices[i].IVoiceInfo_iface;
  *got = n;
  return S_OK;
}
static const IVoiceVectorVtbl vv_vtbl = {
    vv_QueryInterface, vv_AddRef, vv_Release, vv_GetIids, vv_GetRuntimeClassName, vv_GetTrustLevel,
    vv_GetAt, vv_get_Size, vv_IndexOf, vv_GetMany,
};

static HRESULT WINAPI it_QueryInterface(IVoiceIterator *iface, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) ||
      IsEqualIID(riid, &IID___FIIterator_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation) ||
      IsEqualIID(riid, &IID_IAgileObject_)) {
    *out = iface;
    InterlockedIncrement(&((VoiceIter *)iface)->ref);
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI it_AddRef(IVoiceIterator *iface) { return InterlockedIncrement(&((VoiceIter *)iface)->ref); }
static ULONG WINAPI it_Release(IVoiceIterator *iface) {
  LONG r = InterlockedDecrement(&((VoiceIter *)iface)->ref);
  if (!r) mem_free(iface);
  return r;
}
static HRESULT WINAPI it_GetIids(IVoiceIterator *iface, ULONG *count, IID **iids) {
  (void)iface;
  return inspectable_iids(&IID___FIIterator_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation, count, iids);
}
static HRESULT WINAPI it_GetRuntimeClassName(IVoiceIterator *iface, HSTRING *name) {
  (void)iface;
  return hstring_make(L"Windows.Foundation.Collections.IIterator`1<Windows.Media.SpeechSynthesis.VoiceInformation>",
                      name);
}
static HRESULT WINAPI it_GetTrustLevel(IVoiceIterator *iface, TrustLevel *level) {
  (void)iface;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI it_get_Current(IVoiceIterator *iface, IVoiceInfo **value) {
  return vv_GetAt(&g_list.IVoiceVector_iface, ((VoiceIter *)iface)->at, value);
}
static HRESULT WINAPI it_get_HasCurrent(IVoiceIterator *iface, boolean *value) {
  *value = ((VoiceIter *)iface)->at < g_voice_count;
  return S_OK;
}
static HRESULT WINAPI it_MoveNext(IVoiceIterator *iface, boolean *value) {
  VoiceIter *it = (VoiceIter *)iface;
  if (it->at < g_voice_count) it->at++;
  *value = it->at < g_voice_count;
  return S_OK;
}
static HRESULT WINAPI it_GetMany(IVoiceIterator *iface, UINT32 size, IVoiceInfo **items, UINT32 *got) {
  VoiceIter *it = (VoiceIter *)iface;
  HRESULT hr = vv_GetMany(&g_list.IVoiceVector_iface, it->at, size, items, got);
  it->at += *got;
  return hr;
}
static const IVoiceIteratorVtbl it_vtbl = {
    it_QueryInterface, it_AddRef, it_Release, it_GetIids, it_GetRuntimeClassName, it_GetTrustLevel,
    it_get_Current, it_get_HasCurrent, it_MoveNext, it_GetMany,
};

static HRESULT WINAPI vi_list_QueryInterface(IVoiceIterable *iface, REFIID riid, void **out) {
  (void)iface;
  return vv_QueryInterface(&g_list.IVoiceVector_iface, riid, out);
}
static ULONG WINAPI vi_list_AddRef(IVoiceIterable *iface) {
  (void)iface;
  return 2;
}
static ULONG WINAPI vi_list_Release(IVoiceIterable *iface) {
  (void)iface;
  return 1;
}
static HRESULT WINAPI vi_list_GetIids(IVoiceIterable *iface, ULONG *count, IID **iids) {
  (void)iface;
  return inspectable_iids(&IID___FIIterable_1_Windows__CMedia__CSpeechSynthesis__CVoiceInformation, count, iids);
}
static HRESULT WINAPI vi_list_GetRuntimeClassName(IVoiceIterable *iface, HSTRING *name) {
  return vv_GetRuntimeClassName((IVoiceVector *)iface, name);
}
static HRESULT WINAPI vi_list_GetTrustLevel(IVoiceIterable *iface, TrustLevel *level) {
  (void)iface;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI vi_list_First(IVoiceIterable *iface, IVoiceIterator **first) {
  (void)iface;
  VoiceIter *it = mem_zalloc(sizeof *it);
  if (!it) return E_OUTOFMEMORY;
  it->IVoiceIterator_iface.lpVtbl = (IVoiceIteratorVtbl *)&it_vtbl;
  it->ref = 1;
  *first = &it->IVoiceIterator_iface;
  return S_OK;
}
static const IVoiceIterableVtbl vl_vtbl = {
    vi_list_QueryInterface, vi_list_AddRef, vi_list_Release, vi_list_GetIids, vi_list_GetRuntimeClassName,
    vi_list_GetTrustLevel, vi_list_First,
};

static VoiceList g_list = {{(IVoiceVectorVtbl *)&vv_vtbl}, {(IVoiceIterableVtbl *)&vl_vtbl}};

// ---- the speech stream: a WAV file in memory ----

typedef struct {
  ISynthStream ISynthStream_iface;
  IRAStream IRAStream_iface;            // also answers for IRandomAccessStreamWithContentType (no methods of its own)
  IContentType IContentType_iface;
  IClosableT IClosable_iface;
  IInStream IInStream_iface;            // reads from position, as IRandomAccessStream requires
  IOutStream IOutStream_iface;          // refuses writes: the stream is read-only, as Windows makes it
  LONG ref;
  CRITICAL_SECTION cs;                  // the read positions, its own and its input streams'
  BYTE *data;
  UINT32 size;
  UINT64 position;
} SpeechStream;

typedef struct {
  IInStream IInStream_iface;
  IClosableT IClosable_iface;
  LONG ref;
  SpeechStream *stream;   // a reference
  UINT64 position;        // where the next read starts
} InputStream;

static SpeechStream *ss_from_synth(ISynthStream *i) { return CONTAINING_RECORD(i, SpeechStream, ISynthStream_iface); }
static SpeechStream *ss_from_ra(IRAStream *i) { return CONTAINING_RECORD(i, SpeechStream, IRAStream_iface); }
static SpeechStream *ss_from_ct(IContentType *i) { return CONTAINING_RECORD(i, SpeechStream, IContentType_iface); }
static SpeechStream *ss_from_cl(IClosableT *i) { return CONTAINING_RECORD(i, SpeechStream, IClosable_iface); }
static SpeechStream *ss_from_in(IInStream *i) { return CONTAINING_RECORD(i, SpeechStream, IInStream_iface); }
static SpeechStream *ss_from_out(IOutStream *i) { return CONTAINING_RECORD(i, SpeechStream, IOutStream_iface); }

static HRESULT ss_qi(SpeechStream *s, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesisStream))
    *out = &s->ISynthStream_iface;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream) ||
           IsEqualIID(riid, &IID___x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamWithContentType))
    *out = &s->IRAStream_iface;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CStorage_CStreams_CIContentTypeProvider))
    *out = &s->IContentType_iface;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CFoundation_CIClosable))
    *out = &s->IClosable_iface;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CStorage_CStreams_CIInputStream) ||
           IsEqualIID(riid, &IID_SommelierSpeechBytes))
    *out = &s->IInStream_iface;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CStorage_CStreams_CIOutputStream))
    *out = &s->IOutStream_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&s->ref);
  return S_OK;
}
static ULONG ss_release(SpeechStream *s) {
  LONG r = InterlockedDecrement(&s->ref);
  if (!r) {
    DeleteCriticalSection(&s->cs);
    mem_free(s->data);
    mem_free(s);
    module_unlock();
  }
  return r;
}

static HRESULT WINAPI sss_QueryInterface(ISynthStream *i, REFIID riid, void **out) { return ss_qi(ss_from_synth(i), riid, out); }
static ULONG WINAPI sss_AddRef(ISynthStream *i) { return InterlockedIncrement(&ss_from_synth(i)->ref); }
static ULONG WINAPI sss_Release(ISynthStream *i) { return ss_release(ss_from_synth(i)); }
static HRESULT WINAPI sss_GetIids(ISynthStream *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesisStream, count, iids);
}
static HRESULT WINAPI sss_GetRuntimeClassName(ISynthStream *i, HSTRING *name) {
  (void)i;
  return hstring_make(L"Windows.Media.SpeechSynthesis.SpeechSynthesisStream", name);
}
static HRESULT WINAPI sss_GetTrustLevel(ISynthStream *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI sss_get_Markers(ISynthStream *i, __FIVectorView_1_Windows__CMedia__CIMediaMarker **value) {
  (void)i;
  *value = NULL;
  return E_NOTIMPL;
}
static const ISynthStreamVtbl sss_vtbl = {sss_QueryInterface, sss_AddRef, sss_Release, sss_GetIids,
                                          sss_GetRuntimeClassName, sss_GetTrustLevel, sss_get_Markers};

static HRESULT input_stream_create(SpeechStream *s, UINT64 position, IInStream **out);

static HRESULT WINAPI ras_QueryInterface(IRAStream *i, REFIID riid, void **out) { return ss_qi(ss_from_ra(i), riid, out); }
static ULONG WINAPI ras_AddRef(IRAStream *i) { return InterlockedIncrement(&ss_from_ra(i)->ref); }
static ULONG WINAPI ras_Release(IRAStream *i) { return ss_release(ss_from_ra(i)); }
static HRESULT WINAPI ras_GetIids(IRAStream *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream, count, iids);
}
static HRESULT WINAPI ras_GetRuntimeClassName(IRAStream *i, HSTRING *name) {
  return sss_GetRuntimeClassName(&ss_from_ra(i)->ISynthStream_iface, name);
}
static HRESULT WINAPI ras_GetTrustLevel(IRAStream *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI ras_get_Size(IRAStream *i, UINT64 *v) {
  *v = ss_from_ra(i)->size;
  return S_OK;
}
static HRESULT WINAPI ras_put_Size(IRAStream *i, UINT64 v) {
  (void)i;
  (void)v;
  return E_ACCESSDENIED;   // read-only, as Windows makes it
}
static HRESULT WINAPI ras_GetInputStreamAt(IRAStream *i, UINT64 position, IInStream **stream) {
  return input_stream_create(ss_from_ra(i), position, stream);
}
static HRESULT WINAPI ras_GetOutputStreamAt(IRAStream *i, UINT64 position, IOutStream **stream) {
  (void)i;
  (void)position;
  *stream = NULL;
  return E_ACCESSDENIED;
}
static HRESULT WINAPI ras_get_Position(IRAStream *i, UINT64 *v) {
  *v = ss_from_ra(i)->position;
  return S_OK;
}
static HRESULT WINAPI ras_Seek(IRAStream *i, UINT64 position) {
  ss_from_ra(i)->position = position;
  return S_OK;
}
static HRESULT WINAPI ras_CloneStream(IRAStream *i, IRAStream **out) {
  (void)i;
  *out = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI ras_get_CanRead(IRAStream *i, boolean *v) {
  (void)i;
  *v = TRUE;
  return S_OK;
}
static HRESULT WINAPI ras_get_CanWrite(IRAStream *i, boolean *v) {
  (void)i;
  *v = FALSE;
  return S_OK;
}
static const IRAStreamVtbl ras_vtbl = {
    ras_QueryInterface, ras_AddRef, ras_Release, ras_GetIids, ras_GetRuntimeClassName, ras_GetTrustLevel,
    ras_get_Size, ras_put_Size, ras_GetInputStreamAt, ras_GetOutputStreamAt, ras_get_Position, ras_Seek,
    ras_CloneStream, ras_get_CanRead, ras_get_CanWrite,
};

static HRESULT WINAPI ct_QueryInterface(IContentType *i, REFIID riid, void **out) { return ss_qi(ss_from_ct(i), riid, out); }
static ULONG WINAPI ct_AddRef(IContentType *i) { return InterlockedIncrement(&ss_from_ct(i)->ref); }
static ULONG WINAPI ct_Release(IContentType *i) { return ss_release(ss_from_ct(i)); }
static HRESULT WINAPI ct_GetIids(IContentType *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CStorage_CStreams_CIContentTypeProvider, count, iids);
}
static HRESULT WINAPI ct_GetRuntimeClassName(IContentType *i, HSTRING *name) {
  return sss_GetRuntimeClassName(&ss_from_ct(i)->ISynthStream_iface, name);
}
static HRESULT WINAPI ct_GetTrustLevel(IContentType *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI ct_get_ContentType(IContentType *i, HSTRING *v) {
  (void)i;
  return hstring_make(L"audio/wav", v);
}
static const IContentTypeVtbl ct_vtbl = {ct_QueryInterface, ct_AddRef, ct_Release, ct_GetIids,
                                         ct_GetRuntimeClassName, ct_GetTrustLevel, ct_get_ContentType};

static HRESULT WINAPI scl_QueryInterface(IClosableT *i, REFIID riid, void **out) { return ss_qi(ss_from_cl(i), riid, out); }
static ULONG WINAPI scl_AddRef(IClosableT *i) { return InterlockedIncrement(&ss_from_cl(i)->ref); }
static ULONG WINAPI scl_Release(IClosableT *i) { return ss_release(ss_from_cl(i)); }
static HRESULT WINAPI scl_GetIids(IClosableT *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CFoundation_CIClosable, count, iids);
}
static HRESULT WINAPI scl_GetRuntimeClassName(IClosableT *i, HSTRING *name) {
  return sss_GetRuntimeClassName(&ss_from_cl(i)->ISynthStream_iface, name);
}
static HRESULT WINAPI scl_GetTrustLevel(IClosableT *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI scl_Close(IClosableT *i) {
  (void)i;
  return S_OK;   // the bytes go with the last reference
}
static const IClosableVtbl scl_vtbl = {scl_QueryInterface, scl_AddRef, scl_Release, scl_GetIids,
                                       scl_GetRuntimeClassName, scl_GetTrustLevel, scl_Close};

static HRESULT read_into(SpeechStream *s, UINT64 *position, IBufferT *buffer, UINT32 count, IBufferOp **op);

static HRESULT WINAPI ssi_QueryInterface(IInStream *i, REFIID riid, void **out) { return ss_qi(ss_from_in(i), riid, out); }
static ULONG WINAPI ssi_AddRef(IInStream *i) { return InterlockedIncrement(&ss_from_in(i)->ref); }
static ULONG WINAPI ssi_Release(IInStream *i) { return ss_release(ss_from_in(i)); }
static HRESULT WINAPI ssi_GetIids(IInStream *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CStorage_CStreams_CIInputStream, count, iids);
}
static HRESULT WINAPI ssi_GetRuntimeClassName(IInStream *i, HSTRING *name) {
  return sss_GetRuntimeClassName(&ss_from_in(i)->ISynthStream_iface, name);
}
static HRESULT WINAPI ssi_GetTrustLevel(IInStream *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI ssi_ReadAsync(IInStream *i, IBufferT *buffer, UINT32 count,
                                    __x_ABI_CWindows_CStorage_CStreams_CInputStreamOptions options, IBufferOp **op) {
  (void)options;
  SpeechStream *s = ss_from_in(i);
  return read_into(s, &s->position, buffer, count, op);
}
static const IInStreamVtbl ssi_vtbl = {ssi_QueryInterface, ssi_AddRef, ssi_Release, ssi_GetIids,
                                       ssi_GetRuntimeClassName, ssi_GetTrustLevel, ssi_ReadAsync};

static HRESULT WINAPI sso_QueryInterface(IOutStream *i, REFIID riid, void **out) { return ss_qi(ss_from_out(i), riid, out); }
static ULONG WINAPI sso_AddRef(IOutStream *i) { return InterlockedIncrement(&ss_from_out(i)->ref); }
static ULONG WINAPI sso_Release(IOutStream *i) { return ss_release(ss_from_out(i)); }
static HRESULT WINAPI sso_GetIids(IOutStream *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CStorage_CStreams_CIOutputStream, count, iids);
}
static HRESULT WINAPI sso_GetRuntimeClassName(IOutStream *i, HSTRING *name) {
  return sss_GetRuntimeClassName(&ss_from_out(i)->ISynthStream_iface, name);
}
static HRESULT WINAPI sso_GetTrustLevel(IOutStream *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI sso_WriteAsync(IOutStream *i, IBufferT *buffer, __FIAsyncOperationWithProgress_2_UINT32_UINT32 **op) {
  (void)i;
  (void)buffer;
  *op = NULL;
  return E_ACCESSDENIED;
}
static HRESULT WINAPI sso_FlushAsync(IOutStream *i, __FIAsyncOperation_1_boolean **op) {
  (void)i;
  *op = NULL;
  return E_ACCESSDENIED;
}
static const IOutStreamVtbl sso_vtbl = {sso_QueryInterface, sso_AddRef, sso_Release, sso_GetIids,
                                        sso_GetRuntimeClassName, sso_GetTrustLevel, sso_WriteAsync, sso_FlushAsync};

static void put_le(BYTE *p, DWORD v, int bytes) {
  for (int i = 0; i < bytes; ++i) p[i] = (BYTE)(v >> (8 * i));
}

typedef struct {
  BYTE *data;
  UINT32 size, room;
} Growing;

static HRESULT grow_write(void *context, const void *data, ULONG bytes, ULONG *written) {
  Growing *g = context;
  if (g->size + bytes > g->room) {
    UINT32 room = g->room ? g->room : 64 * 1024;
    while (room < g->size + bytes) room *= 2;
    BYTE *more = mem_realloc(g->data, room);
    if (!more) return E_OUTOFMEMORY;
    g->data = more;
    g->room = room;
  }
  memcpy(g->data + g->size, data, bytes);
  g->size += bytes;
  *written = bytes;
  return S_OK;
}

#define WAV_RATE 22050

// The text rendered by the helper as a WAV file; a file with no samples when nothing could be rendered, as callers
// treat an empty render as one to fall back from.
static HRESULT speech_stream_create(const WCHAR *text, const WCHAR *voice, ISynthStream **out) {
  static const WAVEFORMATEX wfx = {WAVE_FORMAT_PCM, 1, WAV_RATE, WAV_RATE * 2, 2, 16, 0};
  Growing g = {NULL, 0, 0};
  BYTE header[44] = {0};
  ULONG put;
  HRESULT hr = grow_write(&g, header, sizeof header, &put);
  if (SUCCEEDED(hr) && text[0]) {
    hr = render_to(grow_write, &g, &wfx, text, voice, 0, 100, NULL, NULL, NULL);
    if (FAILED(hr)) {
      sapi_log("OneCore: rendering failed (%#lx); the stream is empty", hr);
      g.size = sizeof header;
      hr = S_OK;
    }
  }
  if (FAILED(hr)) {
    mem_free(g.data);
    return hr;
  }
  DWORD data = g.size - 44;
  memcpy(g.data, "RIFF", 4);
  put_le(g.data + 4, 36 + data, 4);
  memcpy(g.data + 8, "WAVEfmt ", 8);
  put_le(g.data + 16, 16, 4);
  put_le(g.data + 20, WAVE_FORMAT_PCM, 2);
  put_le(g.data + 22, 1, 2);
  put_le(g.data + 24, WAV_RATE, 4);
  put_le(g.data + 28, WAV_RATE * 2, 4);
  put_le(g.data + 32, 2, 2);
  put_le(g.data + 34, 16, 2);
  memcpy(g.data + 36, "data", 4);
  put_le(g.data + 40, data, 4);
  SpeechStream *s = mem_zalloc(sizeof *s);
  if (!s) {
    mem_free(g.data);
    return E_OUTOFMEMORY;
  }
  s->ISynthStream_iface.lpVtbl = (ISynthStreamVtbl *)&sss_vtbl;
  s->IRAStream_iface.lpVtbl = (IRAStreamVtbl *)&ras_vtbl;
  s->IContentType_iface.lpVtbl = (IContentTypeVtbl *)&ct_vtbl;
  s->IClosable_iface.lpVtbl = (IClosableVtbl *)&scl_vtbl;
  s->IInStream_iface.lpVtbl = (IInStreamVtbl *)&ssi_vtbl;
  s->IOutStream_iface.lpVtbl = (IOutStreamVtbl *)&sso_vtbl;
  s->ref = 1;
  InitializeCriticalSection(&s->cs);
  s->data = g.data;
  s->size = g.size;
  module_lock();
  *out = &s->ISynthStream_iface;
  return S_OK;
}

// An input stream over a speech stream, from GetInputStreamAt.
static InputStream *is_from_in(IInStream *i) { return CONTAINING_RECORD(i, InputStream, IInStream_iface); }
static InputStream *is_from_cl(IClosableT *i) { return CONTAINING_RECORD(i, InputStream, IClosable_iface); }

static HRESULT is_qi(InputStream *s, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID___x_ABI_CWindows_CStorage_CStreams_CIInputStream) ||
      IsEqualIID(riid, &IID_SommelierSpeechBytes))
    *out = &s->IInStream_iface;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CFoundation_CIClosable))
    *out = &s->IClosable_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&s->ref);
  return S_OK;
}
static ULONG is_release(InputStream *s) {
  LONG r = InterlockedDecrement(&s->ref);
  if (!r) {
    ss_release(s->stream);
    mem_free(s);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI isi_QueryInterface(IInStream *i, REFIID riid, void **out) { return is_qi(is_from_in(i), riid, out); }
static ULONG WINAPI isi_AddRef(IInStream *i) { return InterlockedIncrement(&is_from_in(i)->ref); }
static ULONG WINAPI isi_Release(IInStream *i) { return is_release(is_from_in(i)); }
static HRESULT WINAPI isi_GetIids(IInStream *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CStorage_CStreams_CIInputStream, count, iids);
}
static HRESULT WINAPI isi_GetRuntimeClassName(IInStream *i, HSTRING *name) {
  (void)i;
  return hstring_make(L"Windows.Storage.Streams.IInputStream", name);
}
static HRESULT WINAPI isi_GetTrustLevel(IInStream *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI isi_ReadAsync(IInStream *i, IBufferT *buffer, UINT32 count,
                                    __x_ABI_CWindows_CStorage_CStreams_CInputStreamOptions options, IBufferOp **op) {
  (void)options;
  InputStream *in = is_from_in(i);
  return read_into(in->stream, &in->position, buffer, count, op);
}
static const IInStreamVtbl isi_vtbl = {isi_QueryInterface, isi_AddRef, isi_Release, isi_GetIids,
                                       isi_GetRuntimeClassName, isi_GetTrustLevel, isi_ReadAsync};
static HRESULT WINAPI isc_QueryInterface(IClosableT *i, REFIID riid, void **out) { return is_qi(is_from_cl(i), riid, out); }
static ULONG WINAPI isc_AddRef(IClosableT *i) { return InterlockedIncrement(&is_from_cl(i)->ref); }
static ULONG WINAPI isc_Release(IClosableT *i) { return is_release(is_from_cl(i)); }
static HRESULT WINAPI isc_GetIids(IClosableT *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CFoundation_CIClosable, count, iids);
}
static HRESULT WINAPI isc_GetRuntimeClassName(IClosableT *i, HSTRING *name) {
  return isi_GetRuntimeClassName(&is_from_cl(i)->IInStream_iface, name);
}
static HRESULT WINAPI isc_GetTrustLevel(IClosableT *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI isc_Close(IClosableT *i) {
  (void)i;
  return S_OK;
}
static const IClosableVtbl isc_vtbl = {isc_QueryInterface, isc_AddRef, isc_Release, isc_GetIids,
                                       isc_GetRuntimeClassName, isc_GetTrustLevel, isc_Close};

static HRESULT input_stream_create(SpeechStream *s, UINT64 position, IInStream **out) {
  if (!out) return E_POINTER;
  InputStream *in = mem_zalloc(sizeof *in);
  if (!in) return E_OUTOFMEMORY;
  in->IInStream_iface.lpVtbl = (IInStreamVtbl *)&isi_vtbl;
  in->IClosable_iface.lpVtbl = (IClosableVtbl *)&isc_vtbl;
  in->ref = 1;
  in->stream = s;
  InterlockedIncrement(&s->ref);
  in->position = position;
  module_lock();
  *out = &in->IInStream_iface;
  return S_OK;
}

// The speech stream and read position behind an input stream Sommelier made (the stream itself, or one from
// GetInputStreamAt); false for anyone else's.
static bool speech_source(IInStream *source, SpeechStream **stream, UINT64 **position) {
  IInStream *in = NULL;
  if (!source || FAILED(source->lpVtbl->QueryInterface(source, &IID_SommelierSpeechBytes, (void **)&in))) return false;
  bool ours = true;
  if (in->lpVtbl == &isi_vtbl) {
    *stream = is_from_in(in)->stream;
    *position = &is_from_in(in)->position;
  } else if (in->lpVtbl == &ssi_vtbl) {
    *stream = ss_from_in(in);
    *position = &ss_from_in(in)->position;
  } else {
    ours = false;
  }
  in->lpVtbl->Release(in);   // the caller holds the source, which holds the stream
  return ours;
}

// ---- finished asynchronous operations ----
//
// Both kinds are complete from the start: put_Completed calls the handler at once, as WinRT does for an operation
// that has already finished.

typedef struct {
  IStreamOp IStreamOp_iface;
  IAsyncInfo IAsyncInfo_iface;
  LONG ref;
  ISynthStream *result;
  IStreamOpHandler *handler;
  UINT32 id;
} StreamOp;

typedef struct {
  IUintOp IUintOp_iface;
  IAsyncInfo IAsyncInfo_iface;
  LONG ref;
  UINT32 result;
  IUintOpHandler *handler;
  UINT32 id;
} UintOp;

static LONG g_async_id;

static StreamOp *so_from_op(IStreamOp *i) { return CONTAINING_RECORD(i, StreamOp, IStreamOp_iface); }
static StreamOp *so_from_info(IAsyncInfo *i) { return CONTAINING_RECORD(i, StreamOp, IAsyncInfo_iface); }
static HRESULT so_qi(StreamOp *o, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID___FIAsyncOperation_1_Windows__CMedia__CSpeechSynthesis__CSpeechSynthesisStream))
    *out = &o->IStreamOp_iface;
  else if (IsEqualIID(riid, &IID_IAsyncInfo))
    *out = &o->IAsyncInfo_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&o->ref);
  return S_OK;
}
static ULONG so_release(StreamOp *o) {
  LONG r = InterlockedDecrement(&o->ref);
  if (!r) {
    if (o->result) o->result->lpVtbl->Release(o->result);
    if (o->handler) o->handler->lpVtbl->Release(o->handler);
    mem_free(o);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI so_QueryInterface(IStreamOp *i, REFIID riid, void **out) { return so_qi(so_from_op(i), riid, out); }
static ULONG WINAPI so_AddRef(IStreamOp *i) { return InterlockedIncrement(&so_from_op(i)->ref); }
static ULONG WINAPI so_Release(IStreamOp *i) { return so_release(so_from_op(i)); }
static HRESULT WINAPI so_GetIids(IStreamOp *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___FIAsyncOperation_1_Windows__CMedia__CSpeechSynthesis__CSpeechSynthesisStream, count, iids);
}
static HRESULT WINAPI so_GetRuntimeClassName(IStreamOp *i, HSTRING *name) {
  (void)i;
  return hstring_make(L"Windows.Foundation.IAsyncOperation`1<Windows.Media.SpeechSynthesis.SpeechSynthesisStream>", name);
}
static HRESULT WINAPI so_GetTrustLevel(IStreamOp *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI so_put_Completed(IStreamOp *i, IStreamOpHandler *handler) {
  StreamOp *o = so_from_op(i);
  if (!handler) return E_INVALIDARG;
  if (InterlockedCompareExchangePointer((void **)&o->handler, handler, NULL)) return E_ILLEGAL_DELEGATE_ASSIGNMENT;
  handler->lpVtbl->AddRef(handler);
  handler->lpVtbl->Invoke(handler, i, Completed);   // what the handler returns is not the setter's business
  return S_OK;
}
static HRESULT WINAPI so_get_Completed(IStreamOp *i, IStreamOpHandler **handler) {
  StreamOp *o = so_from_op(i);
  *handler = o->handler;
  if (*handler) (*handler)->lpVtbl->AddRef(*handler);
  return S_OK;
}
static HRESULT WINAPI so_GetResults(IStreamOp *i, ISynthStream **results) {
  StreamOp *o = so_from_op(i);
  if (!results) return E_POINTER;
  *results = o->result;
  o->result->lpVtbl->AddRef(o->result);
  return S_OK;
}
static const IStreamOpVtbl so_vtbl = {so_QueryInterface, so_AddRef, so_Release, so_GetIids, so_GetRuntimeClassName,
                                      so_GetTrustLevel, so_put_Completed, so_get_Completed, so_GetResults};

static UintOp *uo_from_op(IUintOp *i) { return CONTAINING_RECORD(i, UintOp, IUintOp_iface); }
static UintOp *uo_from_info(IAsyncInfo *i) { return CONTAINING_RECORD(i, UintOp, IAsyncInfo_iface); }
static HRESULT uo_qi(UintOp *o, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID___FIAsyncOperation_1_UINT32))
    *out = &o->IUintOp_iface;
  else if (IsEqualIID(riid, &IID_IAsyncInfo))
    *out = &o->IAsyncInfo_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&o->ref);
  return S_OK;
}
static ULONG uo_release(UintOp *o) {
  LONG r = InterlockedDecrement(&o->ref);
  if (!r) {
    if (o->handler) o->handler->lpVtbl->Release(o->handler);
    mem_free(o);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI uo_QueryInterface(IUintOp *i, REFIID riid, void **out) { return uo_qi(uo_from_op(i), riid, out); }
static ULONG WINAPI uo_AddRef(IUintOp *i) { return InterlockedIncrement(&uo_from_op(i)->ref); }
static ULONG WINAPI uo_Release(IUintOp *i) { return uo_release(uo_from_op(i)); }
static HRESULT WINAPI uo_GetIids(IUintOp *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___FIAsyncOperation_1_UINT32, count, iids);
}
static HRESULT WINAPI uo_GetRuntimeClassName(IUintOp *i, HSTRING *name) {
  (void)i;
  return hstring_make(L"Windows.Storage.Streams.DataReaderLoadOperation", name);
}
static HRESULT WINAPI uo_GetTrustLevel(IUintOp *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI uo_put_Completed(IUintOp *i, IUintOpHandler *handler) {
  UintOp *o = uo_from_op(i);
  if (!handler) return E_INVALIDARG;
  if (InterlockedCompareExchangePointer((void **)&o->handler, handler, NULL)) return E_ILLEGAL_DELEGATE_ASSIGNMENT;
  handler->lpVtbl->AddRef(handler);
  handler->lpVtbl->Invoke(handler, i, Completed);
  return S_OK;
}
static HRESULT WINAPI uo_get_Completed(IUintOp *i, IUintOpHandler **handler) {
  UintOp *o = uo_from_op(i);
  *handler = o->handler;
  if (*handler) (*handler)->lpVtbl->AddRef(*handler);
  return S_OK;
}
static HRESULT WINAPI uo_GetResults(IUintOp *i, UINT32 *results) {
  if (!results) return E_POINTER;
  *results = uo_from_op(i)->result;
  return S_OK;
}
static const IUintOpVtbl uo_vtbl = {uo_QueryInterface, uo_AddRef, uo_Release, uo_GetIids, uo_GetRuntimeClassName,
                                    uo_GetTrustLevel, uo_put_Completed, uo_get_Completed, uo_GetResults};

// IAsyncInfo for both: the object behind it is told apart by its vtable.
static const IAsyncInfoVtbl so_info_vtbl, uo_info_vtbl;
#define INFO_OBJECT(i, so_expr, uo_expr) ((i)->lpVtbl == &so_info_vtbl ? (so_expr) : (uo_expr))
static HRESULT WINAPI ai_QueryInterface(IAsyncInfo *i, REFIID riid, void **out) {
  return INFO_OBJECT(i, so_qi(so_from_info(i), riid, out), uo_qi(uo_from_info(i), riid, out));
}
static ULONG WINAPI ai_AddRef(IAsyncInfo *i) {
  return INFO_OBJECT(i, (ULONG)InterlockedIncrement(&so_from_info(i)->ref), (ULONG)InterlockedIncrement(&uo_from_info(i)->ref));
}
static ULONG WINAPI ai_Release(IAsyncInfo *i) {
  return INFO_OBJECT(i, so_release(so_from_info(i)), uo_release(uo_from_info(i)));
}
static HRESULT WINAPI ai_GetIids(IAsyncInfo *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID_IAsyncInfo, count, iids);
}
static HRESULT WINAPI ai_GetRuntimeClassName(IAsyncInfo *i, HSTRING *name) {
  return INFO_OBJECT(i, so_GetRuntimeClassName(&so_from_info(i)->IStreamOp_iface, name),
                     uo_GetRuntimeClassName(&uo_from_info(i)->IUintOp_iface, name));
}
static HRESULT WINAPI ai_GetTrustLevel(IAsyncInfo *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI ai_get_Id(IAsyncInfo *i, unsigned int *id) {
  *id = INFO_OBJECT(i, so_from_info(i)->id, uo_from_info(i)->id);
  return S_OK;
}
static HRESULT WINAPI ai_get_Status(IAsyncInfo *i, AsyncStatus *status) {
  (void)i;
  *status = Completed;
  return S_OK;
}
static HRESULT WINAPI ai_get_ErrorCode(IAsyncInfo *i, HRESULT *code) {
  (void)i;
  *code = S_OK;
  return S_OK;
}
static HRESULT WINAPI ai_Cancel(IAsyncInfo *i) {
  (void)i;
  return S_OK;
}
static HRESULT WINAPI ai_Close(IAsyncInfo *i) {
  (void)i;
  return S_OK;
}
static const IAsyncInfoVtbl so_info_vtbl = {ai_QueryInterface, ai_AddRef, ai_Release, ai_GetIids,
                                            ai_GetRuntimeClassName, ai_GetTrustLevel, ai_get_Id, ai_get_Status,
                                            ai_get_ErrorCode, ai_Cancel, ai_Close};
static const IAsyncInfoVtbl uo_info_vtbl = {ai_QueryInterface, ai_AddRef, ai_Release, ai_GetIids,
                                            ai_GetRuntimeClassName, ai_GetTrustLevel, ai_get_Id, ai_get_Status,
                                            ai_get_ErrorCode, ai_Cancel, ai_Close};

static HRESULT stream_op_create(ISynthStream *result, IStreamOp **out) {
  StreamOp *o = mem_zalloc(sizeof *o);
  if (!o) return E_OUTOFMEMORY;
  o->IStreamOp_iface.lpVtbl = (IStreamOpVtbl *)&so_vtbl;
  o->IAsyncInfo_iface.lpVtbl = (IAsyncInfoVtbl *)&so_info_vtbl;
  o->ref = 1;
  o->result = result;   // takes the reference
  o->id = (UINT32)InterlockedIncrement(&g_async_id);
  module_lock();
  *out = &o->IStreamOp_iface;
  return S_OK;
}

static HRESULT uint_op_create(UINT32 result, IUintOp **out) {
  UintOp *o = mem_zalloc(sizeof *o);
  if (!o) return E_OUTOFMEMORY;
  o->IUintOp_iface.lpVtbl = (IUintOpVtbl *)&uo_vtbl;
  o->IAsyncInfo_iface.lpVtbl = (IAsyncInfoVtbl *)&uo_info_vtbl;
  o->ref = 1;
  o->result = result;
  o->id = (UINT32)InterlockedIncrement(&g_async_id);
  module_lock();
  *out = &o->IUintOp_iface;
  return S_OK;
}

// IInputStream::ReadAsync's operation: complete, its result the caller's buffer, filled.
typedef struct {
  IBufferOp IBufferOp_iface;
  IAsyncInfo IAsyncInfo_iface;
  LONG ref;
  IBufferT *result;
  IBufferOpHandler *handler;
  IBufferOpProgress *progress;
  UINT32 id;
} BufferOp;

static BufferOp *bo_from_op(IBufferOp *i) { return CONTAINING_RECORD(i, BufferOp, IBufferOp_iface); }
static BufferOp *bo_from_info(IAsyncInfo *i) { return CONTAINING_RECORD(i, BufferOp, IAsyncInfo_iface); }
static HRESULT bo_qi(BufferOp *o, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID___FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIBuffer_UINT32))
    *out = &o->IBufferOp_iface;
  else if (IsEqualIID(riid, &IID_IAsyncInfo))
    *out = &o->IAsyncInfo_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&o->ref);
  return S_OK;
}
static ULONG bo_release(BufferOp *o) {
  LONG r = InterlockedDecrement(&o->ref);
  if (!r) {
    if (o->result) o->result->lpVtbl->Release(o->result);
    if (o->handler) o->handler->lpVtbl->Release(o->handler);
    if (o->progress) o->progress->lpVtbl->Release(o->progress);
    mem_free(o);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI bo_QueryInterface(IBufferOp *i, REFIID riid, void **out) { return bo_qi(bo_from_op(i), riid, out); }
static ULONG WINAPI bo_AddRef(IBufferOp *i) { return InterlockedIncrement(&bo_from_op(i)->ref); }
static ULONG WINAPI bo_Release(IBufferOp *i) { return bo_release(bo_from_op(i)); }
static HRESULT WINAPI bo_GetIids(IBufferOp *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___FIAsyncOperationWithProgress_2_Windows__CStorage__CStreams__CIBuffer_UINT32, count,
                          iids);
}
static HRESULT WINAPI bo_GetRuntimeClassName(IBufferOp *i, HSTRING *name) {
  (void)i;
  return hstring_make(L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer, UInt32>",
                      name);
}
static HRESULT WINAPI bo_GetTrustLevel(IBufferOp *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI bo_put_Progress(IBufferOp *i, IBufferOpProgress *handler) {
  BufferOp *o = bo_from_op(i);
  if (handler) handler->lpVtbl->AddRef(handler);
  IBufferOpProgress *old = InterlockedExchangePointer((void **)&o->progress, handler);
  if (old) old->lpVtbl->Release(old);
  return S_OK;   // finished already: no progress to report
}
static HRESULT WINAPI bo_get_Progress(IBufferOp *i, IBufferOpProgress **handler) {
  BufferOp *o = bo_from_op(i);
  *handler = o->progress;
  if (*handler) (*handler)->lpVtbl->AddRef(*handler);
  return S_OK;
}
static HRESULT WINAPI bo_put_Completed(IBufferOp *i, IBufferOpHandler *handler) {
  BufferOp *o = bo_from_op(i);
  if (!handler) return E_INVALIDARG;
  if (InterlockedCompareExchangePointer((void **)&o->handler, handler, NULL)) return E_ILLEGAL_DELEGATE_ASSIGNMENT;
  handler->lpVtbl->AddRef(handler);
  handler->lpVtbl->Invoke(handler, i, Completed);
  return S_OK;
}
static HRESULT WINAPI bo_get_Completed(IBufferOp *i, IBufferOpHandler **handler) {
  BufferOp *o = bo_from_op(i);
  *handler = o->handler;
  if (*handler) (*handler)->lpVtbl->AddRef(*handler);
  return S_OK;
}
static HRESULT WINAPI bo_GetResults(IBufferOp *i, IBufferT **results) {
  BufferOp *o = bo_from_op(i);
  if (!results) return E_POINTER;
  *results = o->result;
  o->result->lpVtbl->AddRef(o->result);
  return S_OK;
}
static const IBufferOpVtbl bo_vtbl = {bo_QueryInterface, bo_AddRef, bo_Release, bo_GetIids, bo_GetRuntimeClassName,
                                      bo_GetTrustLevel, bo_put_Progress, bo_get_Progress, bo_put_Completed,
                                      bo_get_Completed, bo_GetResults};

static HRESULT WINAPI bi_QueryInterface(IAsyncInfo *i, REFIID riid, void **out) { return bo_qi(bo_from_info(i), riid, out); }
static ULONG WINAPI bi_AddRef(IAsyncInfo *i) { return InterlockedIncrement(&bo_from_info(i)->ref); }
static ULONG WINAPI bi_Release(IAsyncInfo *i) { return bo_release(bo_from_info(i)); }
static HRESULT WINAPI bi_GetRuntimeClassName(IAsyncInfo *i, HSTRING *name) {
  return bo_GetRuntimeClassName(&bo_from_info(i)->IBufferOp_iface, name);
}
static HRESULT WINAPI bi_get_Id(IAsyncInfo *i, unsigned int *id) {
  *id = bo_from_info(i)->id;
  return S_OK;
}
static const IAsyncInfoVtbl bo_info_vtbl = {bi_QueryInterface, bi_AddRef, bi_Release, ai_GetIids,
                                            bi_GetRuntimeClassName, ai_GetTrustLevel, bi_get_Id, ai_get_Status,
                                            ai_get_ErrorCode, ai_Cancel, ai_Close};

// Copy up to count bytes from the read position into the caller's buffer (no more than it holds), move the
// position on, and hand back the buffer through a finished operation.
static HRESULT read_into(SpeechStream *s, UINT64 *position, IBufferT *buffer, UINT32 count, IBufferOp **op) {
  ByteAccess *bytes = NULL;
  BYTE *dest = NULL;
  UINT32 capacity = 0;
  if (!op) return E_POINTER;
  *op = NULL;
  if (!buffer) return E_INVALIDARG;
  HRESULT hr = buffer->lpVtbl->get_Capacity(buffer, &capacity);
  if (SUCCEEDED(hr)) hr = buffer->lpVtbl->QueryInterface(buffer, &IID_IBufferByteAccess_, (void **)&bytes);
  if (SUCCEEDED(hr)) hr = bytes->lpVtbl->Buffer(bytes, &dest);
  if (SUCCEEDED(hr)) {
    EnterCriticalSection(&s->cs);
    UINT64 left = *position < s->size ? s->size - *position : 0;
    UINT32 n = count < capacity ? count : capacity;
    if (n > left) n = (UINT32)left;
    if (n) memcpy(dest, s->data + *position, n);
    *position += n;
    LeaveCriticalSection(&s->cs);
    hr = buffer->lpVtbl->put_Length(buffer, n);
  }
  if (bytes) bytes->lpVtbl->Release(bytes);
  if (FAILED(hr)) return hr;
  BufferOp *o = mem_zalloc(sizeof *o);
  if (!o) return E_OUTOFMEMORY;
  o->IBufferOp_iface.lpVtbl = (IBufferOpVtbl *)&bo_vtbl;
  o->IAsyncInfo_iface.lpVtbl = (IAsyncInfoVtbl *)&bo_info_vtbl;
  o->ref = 1;
  o->result = buffer;
  buffer->lpVtbl->AddRef(buffer);
  o->id = (UINT32)InterlockedIncrement(&g_async_id);
  module_lock();
  *op = &o->IBufferOp_iface;
  return S_OK;
}

// ---- SpeechSynthesizer ----

typedef struct {
  ISynth ISynth_iface;
  IClosableT IClosable_iface;
  LONG ref;
  CRITICAL_SECTION cs;
  IVoiceInfo *voice;   // a reference (ours are static)
} Synth;

static Synth *sy_from_synth(ISynth *i) { return CONTAINING_RECORD(i, Synth, ISynth_iface); }
static Synth *sy_from_cl(IClosableT *i) { return CONTAINING_RECORD(i, Synth, IClosable_iface); }
static HRESULT sy_qi(Synth *s, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer))
    *out = &s->ISynth_iface;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CFoundation_CIClosable))
    *out = &s->IClosable_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&s->ref);
  return S_OK;
}
static ULONG sy_release(Synth *s) {
  LONG r = InterlockedDecrement(&s->ref);
  if (!r) {
    if (s->voice) s->voice->lpVtbl->Release(s->voice);
    DeleteCriticalSection(&s->cs);
    mem_free(s);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI sy_QueryInterface(ISynth *i, REFIID riid, void **out) { return sy_qi(sy_from_synth(i), riid, out); }
static ULONG WINAPI sy_AddRef(ISynth *i) { return InterlockedIncrement(&sy_from_synth(i)->ref); }
static ULONG WINAPI sy_Release(ISynth *i) { return sy_release(sy_from_synth(i)); }
static HRESULT WINAPI sy_GetIids(ISynth *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CISpeechSynthesizer, count, iids);
}
static HRESULT WINAPI sy_GetRuntimeClassName(ISynth *i, HSTRING *name) {
  (void)i;
  return hstring_make(synth_class, name);
}
static HRESULT WINAPI sy_GetTrustLevel(ISynth *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}

static HRESULT synthesize(Synth *s, HSTRING text, DWORD flags, IStreamOp **op) {
  if (!op) return E_POINTER;
  *op = NULL;
  WCHAR *raw = hstring_text(text);
  WCHAR *say = raw ? speech_text(raw, flags) : NULL;
  mem_free(raw);
  if (!say) return E_OUTOFMEMORY;
  EnterCriticalSection(&s->cs);
  IVoiceInfo *voice = s->voice;
  if (voice) voice->lpVtbl->AddRef(voice);
  LeaveCriticalSection(&s->cs);
  WCHAR *name = render_name(voice);
  if (voice) voice->lpVtbl->Release(voice);
  ISynthStream *stream = NULL;
  HRESULT hr = name ? speech_stream_create(say, name, &stream) : E_OUTOFMEMORY;
  mem_free(name);
  mem_free(say);
  if (SUCCEEDED(hr)) {
    hr = stream_op_create(stream, op);
    if (FAILED(hr)) stream->lpVtbl->Release(stream);
  }
  return hr;
}
static HRESULT WINAPI sy_SynthesizeTextToStreamAsync(ISynth *i, HSTRING text, IStreamOp **op) {
  return synthesize(sy_from_synth(i), text, SPF_IS_NOT_XML, op);
}
static HRESULT WINAPI sy_SynthesizeSsmlToStreamAsync(ISynth *i, HSTRING ssml, IStreamOp **op) {
  return synthesize(sy_from_synth(i), ssml, SPF_IS_XML, op);
}
static HRESULT WINAPI sy_put_Voice(ISynth *i, IVoiceInfo *value) {
  Synth *s = sy_from_synth(i);
  if (!value) return E_INVALIDARG;
  value->lpVtbl->AddRef(value);
  EnterCriticalSection(&s->cs);
  IVoiceInfo *old = s->voice;
  s->voice = value;
  LeaveCriticalSection(&s->cs);
  if (old) old->lpVtbl->Release(old);
  return S_OK;
}
static HRESULT WINAPI sy_get_Voice(ISynth *i, IVoiceInfo **value) {
  Synth *s = sy_from_synth(i);
  if (!value) return E_POINTER;
  EnterCriticalSection(&s->cs);
  *value = s->voice;
  if (*value) (*value)->lpVtbl->AddRef(*value);
  LeaveCriticalSection(&s->cs);
  return *value ? S_OK : E_FAIL;
}
static const ISynthVtbl sy_vtbl = {
    sy_QueryInterface, sy_AddRef, sy_Release, sy_GetIids, sy_GetRuntimeClassName, sy_GetTrustLevel,
    sy_SynthesizeTextToStreamAsync, sy_SynthesizeSsmlToStreamAsync, sy_put_Voice, sy_get_Voice,
};

static HRESULT WINAPI syc_QueryInterface(IClosableT *i, REFIID riid, void **out) { return sy_qi(sy_from_cl(i), riid, out); }
static ULONG WINAPI syc_AddRef(IClosableT *i) { return InterlockedIncrement(&sy_from_cl(i)->ref); }
static ULONG WINAPI syc_Release(IClosableT *i) { return sy_release(sy_from_cl(i)); }
static HRESULT WINAPI syc_GetIids(IClosableT *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CFoundation_CIClosable, count, iids);
}
static HRESULT WINAPI syc_GetRuntimeClassName(IClosableT *i, HSTRING *name) {
  (void)i;
  return hstring_make(synth_class, name);
}
static HRESULT WINAPI syc_GetTrustLevel(IClosableT *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI syc_Close(IClosableT *i) {
  (void)i;
  return S_OK;
}
static const IClosableVtbl syc_vtbl = {syc_QueryInterface, syc_AddRef, syc_Release, syc_GetIids,
                                       syc_GetRuntimeClassName, syc_GetTrustLevel, syc_Close};

static HRESULT synth_create(IInspectable **out) {
  ensure_voices();
  Synth *s = mem_zalloc(sizeof *s);
  if (!s) return E_OUTOFMEMORY;
  s->ISynth_iface.lpVtbl = (ISynthVtbl *)&sy_vtbl;
  s->IClosable_iface.lpVtbl = (IClosableVtbl *)&syc_vtbl;
  s->ref = 1;
  InitializeCriticalSection(&s->cs);
  if (g_voice_count) s->voice = &g_voices[g_default_voice].IVoiceInfo_iface;
  module_lock();
  *out = (IInspectable *)&s->ISynth_iface;
  return S_OK;
}

// ---- SpeechSynthesizer's factory: activation, AllVoices and DefaultVoice ----

typedef struct {
  IActivationFactory IActivationFactory_iface;
  IVoicesStatic IVoicesStatic_iface;
} SynthFactory;

static SynthFactory g_synth_factory;

static HRESULT WINAPI sf_QueryInterface(IActivationFactory *i, REFIID riid, void **out) {
  (void)i;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID_IActivationFactory))
    *out = &g_synth_factory.IActivationFactory_iface;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic))
    *out = &g_synth_factory.IVoicesStatic_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  return S_OK;
}
static ULONG WINAPI sf_AddRef(IActivationFactory *i) {
  (void)i;
  return 2;
}
static ULONG WINAPI sf_Release(IActivationFactory *i) {
  (void)i;
  return 1;
}
static HRESULT WINAPI sf_GetIids(IActivationFactory *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID_IActivationFactory, count, iids);
}
static HRESULT WINAPI sf_GetRuntimeClassName(IActivationFactory *i, HSTRING *name) {
  (void)i;
  return hstring_make(synth_class, name);
}
static HRESULT WINAPI sf_GetTrustLevel(IActivationFactory *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI sf_ActivateInstance(IActivationFactory *i, IInspectable **out) {
  (void)i;
  if (!out) return E_POINTER;
  return synth_create(out);
}
static const IActivationFactoryVtbl sf_vtbl = {sf_QueryInterface, sf_AddRef, sf_Release, sf_GetIids,
                                               sf_GetRuntimeClassName, sf_GetTrustLevel, sf_ActivateInstance};

static HRESULT WINAPI ivs_QueryInterface(IVoicesStatic *i, REFIID riid, void **out) {
  (void)i;
  return sf_QueryInterface(&g_synth_factory.IActivationFactory_iface, riid, out);
}
static ULONG WINAPI ivs_AddRef(IVoicesStatic *i) {
  (void)i;
  return 2;
}
static ULONG WINAPI ivs_Release(IVoicesStatic *i) {
  (void)i;
  return 1;
}
static HRESULT WINAPI ivs_GetIids(IVoicesStatic *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CMedia_CSpeechSynthesis_CIInstalledVoicesStatic, count, iids);
}
static HRESULT WINAPI ivs_GetRuntimeClassName(IVoicesStatic *i, HSTRING *name) {
  (void)i;
  return hstring_make(synth_class, name);
}
static HRESULT WINAPI ivs_GetTrustLevel(IVoicesStatic *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI ivs_get_AllVoices(IVoicesStatic *i, IVoiceVector **value) {
  (void)i;
  if (!value) return E_POINTER;
  ensure_voices();
  *value = &g_list.IVoiceVector_iface;
  return S_OK;
}
static HRESULT WINAPI ivs_get_DefaultVoice(IVoicesStatic *i, IVoiceInfo **value) {
  (void)i;
  if (!value) return E_POINTER;
  ensure_voices();
  *value = g_voice_count ? &g_voices[g_default_voice].IVoiceInfo_iface : NULL;
  return *value ? S_OK : E_FAIL;
}
static const IVoicesStaticVtbl ivs_vtbl = {ivs_QueryInterface, ivs_AddRef, ivs_Release, ivs_GetIids,
                                           ivs_GetRuntimeClassName, ivs_GetTrustLevel, ivs_get_AllVoices,
                                           ivs_get_DefaultVoice};

static SynthFactory g_synth_factory = {{(IActivationFactoryVtbl *)&sf_vtbl}, {(IVoicesStaticVtbl *)&ivs_vtbl}};

// ---- DataReader, over Sommelier's speech streams ----

typedef enum { ByteOrder_Little = 0, ByteOrder_Big = 1 } ByteOrderT;
typedef enum { Encoding_Utf8 = 0, Encoding_Utf16LE = 1, Encoding_Utf16BE = 2 } EncodingT;

typedef struct DataReader DataReader;
typedef struct {
  HRESULT(STDMETHODCALLTYPE *QueryInterface)(DataReader *, REFIID, void **);
  ULONG(STDMETHODCALLTYPE *AddRef)(DataReader *);
  ULONG(STDMETHODCALLTYPE *Release)(DataReader *);
  HRESULT(STDMETHODCALLTYPE *GetIids)(DataReader *, ULONG *, IID **);
  HRESULT(STDMETHODCALLTYPE *GetRuntimeClassName)(DataReader *, HSTRING *);
  HRESULT(STDMETHODCALLTYPE *GetTrustLevel)(DataReader *, TrustLevel *);
  HRESULT(STDMETHODCALLTYPE *get_UnconsumedBufferLength)(DataReader *, UINT32 *);
  HRESULT(STDMETHODCALLTYPE *get_UnicodeEncoding)(DataReader *, INT32 *);
  HRESULT(STDMETHODCALLTYPE *put_UnicodeEncoding)(DataReader *, INT32);
  HRESULT(STDMETHODCALLTYPE *get_ByteOrder)(DataReader *, INT32 *);
  HRESULT(STDMETHODCALLTYPE *put_ByteOrder)(DataReader *, INT32);
  HRESULT(STDMETHODCALLTYPE *get_InputStreamOptions)(DataReader *, UINT32 *);
  HRESULT(STDMETHODCALLTYPE *put_InputStreamOptions)(DataReader *, UINT32);
  HRESULT(STDMETHODCALLTYPE *ReadByte)(DataReader *, BYTE *);
  HRESULT(STDMETHODCALLTYPE *ReadBytes)(DataReader *, UINT32, BYTE *);
  HRESULT(STDMETHODCALLTYPE *ReadBuffer)(DataReader *, UINT32, IBufferT **);
  HRESULT(STDMETHODCALLTYPE *ReadBoolean)(DataReader *, boolean *);
  HRESULT(STDMETHODCALLTYPE *ReadGuid)(DataReader *, GUID *);
  HRESULT(STDMETHODCALLTYPE *ReadInt16)(DataReader *, INT16 *);
  HRESULT(STDMETHODCALLTYPE *ReadInt32)(DataReader *, INT32 *);
  HRESULT(STDMETHODCALLTYPE *ReadInt64)(DataReader *, INT64 *);
  HRESULT(STDMETHODCALLTYPE *ReadUInt16)(DataReader *, UINT16 *);
  HRESULT(STDMETHODCALLTYPE *ReadUInt32)(DataReader *, UINT32 *);
  HRESULT(STDMETHODCALLTYPE *ReadUInt64)(DataReader *, UINT64 *);
  HRESULT(STDMETHODCALLTYPE *ReadSingle)(DataReader *, FLOAT *);
  HRESULT(STDMETHODCALLTYPE *ReadDouble)(DataReader *, DOUBLE *);
  HRESULT(STDMETHODCALLTYPE *ReadString)(DataReader *, UINT32, HSTRING *);
  HRESULT(STDMETHODCALLTYPE *ReadDateTime)(DataReader *, INT64 *);
  HRESULT(STDMETHODCALLTYPE *ReadTimeSpan)(DataReader *, INT64 *);
  HRESULT(STDMETHODCALLTYPE *LoadAsync)(DataReader *, UINT32, IUintOp **);
  HRESULT(STDMETHODCALLTYPE *DetachBuffer)(DataReader *, IBufferT **);
  HRESULT(STDMETHODCALLTYPE *DetachStream)(DataReader *, IInStream **);
} DataReaderVtbl;

struct DataReader {
  const DataReaderVtbl *lpVtbl;
  IClosableT IClosable_iface;
  LONG ref;
  CRITICAL_SECTION cs;
  IInStream *source;      // a reference, or NULL once detached
  BYTE *loaded;           // bytes loaded and not yet read
  UINT32 start, end, room;
  INT32 encoding, order;
  UINT32 options;
};

static const DataReaderVtbl dr_vtbl;

static DataReader *dr_from_cl(IClosableT *i) { return CONTAINING_RECORD(i, DataReader, IClosable_iface); }
static HRESULT dr_qi(DataReader *r, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID_IDataReader_))
    *out = r;
  else if (IsEqualIID(riid, &IID___x_ABI_CWindows_CFoundation_CIClosable))
    *out = &r->IClosable_iface;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&r->ref);
  return S_OK;
}
static ULONG dr_release(DataReader *r) {
  LONG n = InterlockedDecrement(&r->ref);
  if (!n) {
    if (r->source) r->source->lpVtbl->Release(r->source);
    mem_free(r->loaded);
    DeleteCriticalSection(&r->cs);
    mem_free(r);
    module_unlock();
  }
  return n;
}
static HRESULT WINAPI dr_QueryInterface(DataReader *r, REFIID riid, void **out) { return dr_qi(r, riid, out); }
static ULONG WINAPI dr_AddRef(DataReader *r) { return InterlockedIncrement(&r->ref); }
static ULONG WINAPI dr_Release(DataReader *r) { return dr_release(r); }
static HRESULT WINAPI dr_GetIids(DataReader *r, ULONG *count, IID **iids) {
  (void)r;
  return inspectable_iids(&IID_IDataReader_, count, iids);
}
static HRESULT WINAPI dr_GetRuntimeClassName(DataReader *r, HSTRING *name) {
  (void)r;
  return hstring_make(reader_class, name);
}
static HRESULT WINAPI dr_GetTrustLevel(DataReader *r, TrustLevel *level) {
  (void)r;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI dr_get_UnconsumedBufferLength(DataReader *r, UINT32 *v) {
  EnterCriticalSection(&r->cs);
  *v = r->end - r->start;
  LeaveCriticalSection(&r->cs);
  return S_OK;
}
static HRESULT WINAPI dr_get_UnicodeEncoding(DataReader *r, INT32 *v) {
  *v = r->encoding;
  return S_OK;
}
static HRESULT WINAPI dr_put_UnicodeEncoding(DataReader *r, INT32 v) {
  r->encoding = v;
  return S_OK;
}
static HRESULT WINAPI dr_get_ByteOrder(DataReader *r, INT32 *v) {
  *v = r->order;
  return S_OK;
}
static HRESULT WINAPI dr_put_ByteOrder(DataReader *r, INT32 v) {
  r->order = v;
  return S_OK;
}
static HRESULT WINAPI dr_get_InputStreamOptions(DataReader *r, UINT32 *v) {
  *v = r->options;
  return S_OK;
}
static HRESULT WINAPI dr_put_InputStreamOptions(DataReader *r, UINT32 v) {
  r->options = v;
  return S_OK;
}

// Take n loaded bytes, or fail as Windows does when fewer are loaded.
static HRESULT take(DataReader *r, void *out, UINT32 n) {
  EnterCriticalSection(&r->cs);
  HRESULT hr = S_OK;
  if (r->end - r->start < n) {
    hr = E_BOUNDS;
  } else {
    if (n) memcpy(out, r->loaded + r->start, n);
    r->start += n;
  }
  LeaveCriticalSection(&r->cs);
  return hr;
}

// A number of n bytes in the reader's byte order.
static HRESULT take_number(DataReader *r, void *out, UINT32 n) {
  BYTE b[8];
  HRESULT hr = take(r, b, n);
  if (FAILED(hr)) return hr;
  BYTE *o = out;
  for (UINT32 i = 0; i < n; ++i) o[i] = r->order == ByteOrder_Big ? b[n - 1 - i] : b[i];
  return S_OK;
}
static HRESULT WINAPI dr_ReadByte(DataReader *r, BYTE *v) { return take(r, v, 1); }
static HRESULT WINAPI dr_ReadBytes(DataReader *r, UINT32 n, BYTE *v) { return take(r, v, n); }
static HRESULT WINAPI dr_ReadBuffer(DataReader *r, UINT32 n, IBufferT **v) {
  (void)r;
  (void)n;
  *v = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI dr_ReadBoolean(DataReader *r, boolean *v) {
  BYTE b;
  HRESULT hr = take(r, &b, 1);
  if (SUCCEEDED(hr)) *v = b != 0;
  return hr;
}
// A GUID's first three fields are numbers in the reader's byte order; the last eight bytes are as they come.
static HRESULT WINAPI dr_ReadGuid(DataReader *r, GUID *v) {
  BYTE b[16];
  HRESULT hr = take(r, b, 16);
  if (FAILED(hr)) return hr;
  bool big = r->order == ByteOrder_Big;
  v->Data1 = big ? (DWORD)b[0] << 24 | (DWORD)b[1] << 16 | (DWORD)b[2] << 8 | b[3]
                 : (DWORD)b[3] << 24 | (DWORD)b[2] << 16 | (DWORD)b[1] << 8 | b[0];
  v->Data2 = big ? (WORD)(b[4] << 8 | b[5]) : (WORD)(b[5] << 8 | b[4]);
  v->Data3 = big ? (WORD)(b[6] << 8 | b[7]) : (WORD)(b[7] << 8 | b[6]);
  memcpy(v->Data4, b + 8, 8);
  return S_OK;
}
static HRESULT WINAPI dr_ReadInt16(DataReader *r, INT16 *v) { return take_number(r, v, 2); }
static HRESULT WINAPI dr_ReadInt32(DataReader *r, INT32 *v) { return take_number(r, v, 4); }
static HRESULT WINAPI dr_ReadInt64(DataReader *r, INT64 *v) { return take_number(r, v, 8); }
static HRESULT WINAPI dr_ReadUInt16(DataReader *r, UINT16 *v) { return take_number(r, v, 2); }
static HRESULT WINAPI dr_ReadUInt32(DataReader *r, UINT32 *v) { return take_number(r, v, 4); }
static HRESULT WINAPI dr_ReadUInt64(DataReader *r, UINT64 *v) { return take_number(r, v, 8); }
static HRESULT WINAPI dr_ReadSingle(DataReader *r, FLOAT *v) { return take_number(r, v, 4); }
static HRESULT WINAPI dr_ReadDouble(DataReader *r, DOUBLE *v) { return take_number(r, v, 8); }
static HRESULT WINAPI dr_ReadString(DataReader *r, UINT32 units, HSTRING *v) {
  *v = NULL;
  // Checked against what is loaded before anything is allocated: a count past it fails, as on Windows.
  UINT64 wanted = r->encoding == Encoding_Utf8 ? (UINT64)units : (UINT64)units * 2;
  UINT32 loaded = 0;
  dr_get_UnconsumedBufferLength(r, &loaded);
  if (wanted > loaded) return E_BOUNDS;
  UINT32 bytes = (UINT32)wanted;
  BYTE *raw = mem_alloc(bytes + 2);
  if (!raw) return E_OUTOFMEMORY;
  HRESULT hr = take(r, raw, bytes);
  WCHAR *text = NULL;
  UINT32 length = 0;
  if (SUCCEEDED(hr)) {
    if (r->encoding == Encoding_Utf8) {
      int n = bytes ? MultiByteToWideChar(CP_UTF8, 0, (char *)raw, (int)bytes, NULL, 0) : 0;
      text = mem_alloc((SIZE_T)(n + 1) * sizeof(WCHAR));
      if (text && n > 0) n = MultiByteToWideChar(CP_UTF8, 0, (char *)raw, (int)bytes, text, n);
      length = n > 0 ? (UINT32)n : 0;
    } else {
      text = mem_alloc((SIZE_T)(units + 1) * sizeof(WCHAR));
      for (UINT32 i = 0; text && i < units; ++i)
        text[i] = r->encoding == Encoding_Utf16BE ? (WCHAR)(raw[2 * i] << 8 | raw[2 * i + 1])
                                                   : (WCHAR)(raw[2 * i] | raw[2 * i + 1] << 8);
      length = units;
    }
    hr = text ? hstring_make_n(text, length, v) : E_OUTOFMEMORY;
  }
  mem_free(text);
  mem_free(raw);
  return hr;
}
static HRESULT WINAPI dr_ReadDateTime(DataReader *r, INT64 *v) { return take_number(r, v, 8); }
static HRESULT WINAPI dr_ReadTimeSpan(DataReader *r, INT64 *v) { return take_number(r, v, 8); }

static HRESULT WINAPI dr_LoadAsync(DataReader *r, UINT32 count, IUintOp **op) {
  if (!op) return E_POINTER;
  *op = NULL;
  EnterCriticalSection(&r->cs);
  SpeechStream *s = NULL;
  UINT64 *position = NULL;
  HRESULT hr = S_OK;
  UINT32 got = 0;
  if (!r->source) {
    hr = E_ILLEGAL_METHOD_CALL;
  } else if (!speech_source(r->source, &s, &position)) {
    sapi_log("OneCore: this DataReader reads only Sommelier's speech streams");
    hr = E_NOTIMPL;
  } else {
    EnterCriticalSection(&s->cs);
    UINT64 left = *position < s->size ? s->size - *position : 0;
    got = count < left ? count : (UINT32)left;
    // Unread bytes move to the front, and the new ones go after them.
    UINT32 keep = r->end - r->start;
    if (keep + got > r->room) {
      BYTE *more = mem_alloc(keep + got);
      if (!more) hr = E_OUTOFMEMORY;
      else {
        if (keep) memcpy(more, r->loaded + r->start, keep);
        mem_free(r->loaded);
        r->loaded = more;
        r->room = keep + got;
      }
    } else if (keep && r->start) {
      memmove(r->loaded, r->loaded + r->start, keep);
    }
    if (SUCCEEDED(hr)) {
      r->start = 0;
      r->end = keep;
      if (got) memcpy(r->loaded + keep, s->data + *position, got);
      r->end += got;
      *position += got;
    }
    LeaveCriticalSection(&s->cs);
  }
  LeaveCriticalSection(&r->cs);
  return SUCCEEDED(hr) ? uint_op_create(got, op) : hr;
}
static HRESULT WINAPI dr_DetachBuffer(DataReader *r, IBufferT **v) {
  (void)r;
  *v = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI dr_DetachStream(DataReader *r, IInStream **v) {
  EnterCriticalSection(&r->cs);
  *v = r->source;
  r->source = NULL;
  LeaveCriticalSection(&r->cs);
  return S_OK;
}
static const DataReaderVtbl dr_vtbl = {
    dr_QueryInterface, dr_AddRef, dr_Release, dr_GetIids, dr_GetRuntimeClassName, dr_GetTrustLevel,
    dr_get_UnconsumedBufferLength, dr_get_UnicodeEncoding, dr_put_UnicodeEncoding, dr_get_ByteOrder, dr_put_ByteOrder,
    dr_get_InputStreamOptions, dr_put_InputStreamOptions, dr_ReadByte, dr_ReadBytes, dr_ReadBuffer, dr_ReadBoolean,
    dr_ReadGuid, dr_ReadInt16, dr_ReadInt32, dr_ReadInt64, dr_ReadUInt16, dr_ReadUInt32, dr_ReadUInt64, dr_ReadSingle,
    dr_ReadDouble, dr_ReadString, dr_ReadDateTime, dr_ReadTimeSpan, dr_LoadAsync, dr_DetachBuffer, dr_DetachStream,
};

static HRESULT WINAPI drc_QueryInterface(IClosableT *i, REFIID riid, void **out) { return dr_qi(dr_from_cl(i), riid, out); }
static ULONG WINAPI drc_AddRef(IClosableT *i) { return InterlockedIncrement(&dr_from_cl(i)->ref); }
static ULONG WINAPI drc_Release(IClosableT *i) { return dr_release(dr_from_cl(i)); }
static HRESULT WINAPI drc_GetIids(IClosableT *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID___x_ABI_CWindows_CFoundation_CIClosable, count, iids);
}
static HRESULT WINAPI drc_GetRuntimeClassName(IClosableT *i, HSTRING *name) {
  (void)i;
  return hstring_make(reader_class, name);
}
static HRESULT WINAPI drc_GetTrustLevel(IClosableT *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI drc_Close(IClosableT *i) {
  DataReader *r = dr_from_cl(i);
  EnterCriticalSection(&r->cs);
  IInStream *source = r->source;
  r->source = NULL;
  LeaveCriticalSection(&r->cs);
  if (source) source->lpVtbl->Release(source);
  return S_OK;
}
static const IClosableVtbl drc_vtbl = {drc_QueryInterface, drc_AddRef, drc_Release, drc_GetIids,
                                       drc_GetRuntimeClassName, drc_GetTrustLevel, drc_Close};

// The factory: IActivationFactory (a reader needs a stream, so ActivateInstance is refused) and IDataReaderFactory.
typedef struct ReaderFactory ReaderFactory;
typedef struct {
  HRESULT(STDMETHODCALLTYPE *QueryInterface)(ReaderFactory *, REFIID, void **);
  ULONG(STDMETHODCALLTYPE *AddRef)(ReaderFactory *);
  ULONG(STDMETHODCALLTYPE *Release)(ReaderFactory *);
  HRESULT(STDMETHODCALLTYPE *GetIids)(ReaderFactory *, ULONG *, IID **);
  HRESULT(STDMETHODCALLTYPE *GetRuntimeClassName)(ReaderFactory *, HSTRING *);
  HRESULT(STDMETHODCALLTYPE *GetTrustLevel)(ReaderFactory *, TrustLevel *);
  HRESULT(STDMETHODCALLTYPE *CreateDataReader)(ReaderFactory *, IInStream *, DataReader **);
} ReaderFactoryVtbl;
struct ReaderFactory {
  IActivationFactory IActivationFactory_iface;
  const ReaderFactoryVtbl *lpVtbl;   // IDataReaderFactory
};
static ReaderFactory g_reader_factory;

static HRESULT WINAPI rf_QueryInterface(IActivationFactory *i, REFIID riid, void **out) {
  (void)i;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable) || IsEqualIID(riid, &IID_IAgileObject_) ||
      IsEqualIID(riid, &IID_IActivationFactory))
    *out = &g_reader_factory.IActivationFactory_iface;
  else if (IsEqualIID(riid, &IID_IDataReaderFactory_))
    *out = &g_reader_factory.lpVtbl;
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  return S_OK;
}
static ULONG WINAPI rf_AddRef(IActivationFactory *i) {
  (void)i;
  return 2;
}
static ULONG WINAPI rf_Release(IActivationFactory *i) {
  (void)i;
  return 1;
}
static HRESULT WINAPI rf_GetIids(IActivationFactory *i, ULONG *count, IID **iids) {
  (void)i;
  return inspectable_iids(&IID_IDataReaderFactory_, count, iids);
}
static HRESULT WINAPI rf_GetRuntimeClassName(IActivationFactory *i, HSTRING *name) {
  (void)i;
  return hstring_make(reader_class, name);
}
static HRESULT WINAPI rf_GetTrustLevel(IActivationFactory *i, TrustLevel *level) {
  (void)i;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI rf_ActivateInstance(IActivationFactory *i, IInspectable **out) {
  (void)i;
  *out = NULL;
  return E_NOTIMPL;
}
static const IActivationFactoryVtbl rf_vtbl = {rf_QueryInterface, rf_AddRef, rf_Release, rf_GetIids,
                                               rf_GetRuntimeClassName, rf_GetTrustLevel, rf_ActivateInstance};

static ReaderFactory *rff(ReaderFactory *f) { return CONTAINING_RECORD((void *)f, ReaderFactory, lpVtbl); }
static HRESULT WINAPI drf_QueryInterface(ReaderFactory *f, REFIID riid, void **out) {
  return rf_QueryInterface(&rff(f)->IActivationFactory_iface, riid, out);
}
static ULONG WINAPI drf_AddRef(ReaderFactory *f) {
  (void)f;
  return 2;
}
static ULONG WINAPI drf_Release(ReaderFactory *f) {
  (void)f;
  return 1;
}
static HRESULT WINAPI drf_GetIids(ReaderFactory *f, ULONG *count, IID **iids) {
  (void)f;
  return inspectable_iids(&IID_IDataReaderFactory_, count, iids);
}
static HRESULT WINAPI drf_GetRuntimeClassName(ReaderFactory *f, HSTRING *name) {
  (void)f;
  return hstring_make(reader_class, name);
}
static HRESULT WINAPI drf_GetTrustLevel(ReaderFactory *f, TrustLevel *level) {
  (void)f;
  *level = BaseTrust;
  return S_OK;
}
static HRESULT WINAPI drf_CreateDataReader(ReaderFactory *f, IInStream *source, DataReader **out) {
  (void)f;
  if (!out) return E_POINTER;
  *out = NULL;
  if (!source) return E_INVALIDARG;
  DataReader *r = mem_zalloc(sizeof *r);
  if (!r) return E_OUTOFMEMORY;
  r->lpVtbl = &dr_vtbl;
  r->IClosable_iface.lpVtbl = (IClosableVtbl *)&drc_vtbl;
  r->ref = 1;
  InitializeCriticalSection(&r->cs);
  r->order = ByteOrder_Big;   // Windows' default; callers reading little-endian data set it
  r->source = source;
  source->lpVtbl->AddRef(source);
  module_lock();
  *out = r;
  return S_OK;
}
static const ReaderFactoryVtbl drf_vtbl = {drf_QueryInterface, drf_AddRef, drf_Release, drf_GetIids,
                                           drf_GetRuntimeClassName, drf_GetTrustLevel, drf_CreateDataReader};

static ReaderFactory g_reader_factory = {{(IActivationFactoryVtbl *)&rf_vtbl}, &drf_vtbl};

// ---- the entry point ----

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory) {
  if (!factory) return E_POINTER;
  *factory = NULL;
  WCHAR *name = hstring_text(classid);
  HRESULT hr = CLASS_E_CLASSNOTAVAILABLE;
  if (name && wstr_ieq(name, synth_class)) {
    *factory = &g_synth_factory.IActivationFactory_iface;
    hr = S_OK;
  } else if (name && wstr_ieq(name, reader_class)) {
    *factory = &g_reader_factory.IActivationFactory_iface;
    hr = S_OK;
  }
  sapi_log("OneCore: activation factory for %ls: %#lx", name ? name : L"?", hr);
  mem_free(name);
  if (SUCCEEDED(hr)) module_lock();   // static factories: the DLL stays from here on
  return hr;
}
