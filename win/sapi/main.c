// sommelier_sapi.dll: the COM server, its registration, and helpers shared by the rest. See sapi_private.h.
#include <initguid.h>
#include "sapi_private.h"

DEFINE_GUID(CLSID_SommelierVoice, 0xea0570ed, 0xcf91, 0x40e5, 0x80, 0xda, 0x19, 0xdb, 0xbf, 0xbf, 0xf8, 0x6c);
DEFINE_GUID(CLSID_SommelierMemoryStream, 0xafc32051, 0xc655, 0x4d28, 0xb4, 0xe8, 0x84, 0xe5, 0x4a, 0xd7, 0x8e, 0x1d);
DEFINE_GUID(CLSID_SommelierFileStream, 0xed72fc7c, 0xfed7, 0x4b5f, 0x8e, 0xd4, 0x96, 0x1d, 0x1a, 0x3a, 0x4c, 0x09);
DEFINE_GUID(CLSID_SommelierEngine, 0x223fd282, 0xe0c9, 0x4cfd, 0x8a, 0xc0, 0xc9, 0xf7, 0xd6, 0x81, 0xea, 0x2c);
DEFINE_GUID(LIBID_SommelierSpeechLib, 0x888e36f0, 0xe5b4, 0x4d9a, 0xb3, 0x8a, 0x33, 0xeb, 0xa1, 0xe0, 0xca, 0x4b);
DEFINE_GUID(IID_SommelierInnerToken, 0x56464b02, 0x72f5, 0x4532, 0x84, 0x61, 0xba, 0x99, 0x9e, 0x83, 0x5a, 0x67);
DEFINE_GUID(SPDFID_WaveFormatEx_, 0xc31adbae, 0x527f, 0x4ff5, 0xa2, 0x30, 0xf6, 0x2b, 0xb6, 0x1f, 0xf7, 0x0c);
DEFINE_GUID(SPDFID_Text_, 0x7ceef9f9, 0x3d13, 0x11d2, 0x9e, 0xe7, 0x00, 0xc0, 0x4f, 0x79, 0x73, 0x96);
DEFINE_GUID(DIID_ISpeechVoiceEvents_, 0xa372acd1, 0x3bef, 0x4bbd, 0x8f, 0xfb, 0xcb, 0x3e, 0x2b, 0x41, 0x6a, 0xf8);
DEFINE_GUID(IID_ISpTTSEngine_, 0xa74d7c8e, 0x4cc5, 0x4f2f, 0xa6, 0xeb, 0x80, 0x4d, 0xee, 0x18, 0x50, 0x0e);

HINSTANCE g_module;
static LONG g_locks;

void module_lock(void) { InterlockedIncrement(&g_locks); }
void module_unlock(void) { InterlockedDecrement(&g_locks); }

// ---- no C runtime: what the compiler may still call ----

__attribute__((optimize("no-tree-loop-distribute-patterns"))) void *memset(void *dst, int c, size_t n) {
  unsigned char *d = dst;
  while (n--) *d++ = (unsigned char)c;
  return dst;
}

__attribute__((optimize("no-tree-loop-distribute-patterns"))) void *memcpy(void *dst, const void *src, size_t n) {
  unsigned char *d = dst;
  const unsigned char *s = src;
  while (n--) *d++ = *s++;
  return dst;
}

__attribute__((optimize("no-tree-loop-distribute-patterns"))) void *memmove(void *dst, const void *src, size_t n) {
  unsigned char *d = dst;
  const unsigned char *s = src;
  if (d < s) {
    while (n--) *d++ = *s++;
  } else {
    d += n;
    s += n;
    while (n--) *--d = *--s;
  }
  return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
  const unsigned char *x = a, *y = b;
  for (; n; --n, ++x, ++y)
    if (*x != *y) return *x < *y ? -1 : 1;
  return 0;
}

void *mem_alloc(SIZE_T bytes) { return HeapAlloc(GetProcessHeap(), 0, bytes ? bytes : 1); }
void *mem_zalloc(SIZE_T bytes) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes ? bytes : 1); }
void *mem_realloc(void *p, SIZE_T bytes) {
  return p ? HeapReAlloc(GetProcessHeap(), 0, p, bytes ? bytes : 1) : mem_alloc(bytes);
}
void mem_free(void *p) {
  if (p) HeapFree(GetProcessHeap(), 0, p);
}

int wstr_len(const WCHAR *s) {
  int n = 0;
  if (s)
    while (s[n]) ++n;
  return n;
}

WCHAR *wstr_dup(const WCHAR *s, int len) {
  if (len < 0) len = wstr_len(s);
  WCHAR *d = mem_alloc((SIZE_T)(len + 1) * sizeof(WCHAR));
  if (!d) return NULL;
  if (len) memcpy(d, s, (size_t)len * sizeof(WCHAR));
  d[len] = 0;
  return d;
}

static WCHAR lower(WCHAR c) { return c >= L'A' && c <= L'Z' ? (WCHAR)(c + 32) : c; }

bool wstr_ieq(const WCHAR *a, const WCHAR *b) {
  if (!a || !b) return a == b;
  while (*a && lower(*a) == lower(*b)) ++a, ++b;
  return lower(*a) == lower(*b);
}

void sapi_log(const char *format, ...) {
  static int enabled = -1;
  if (enabled < 0) enabled = GetEnvironmentVariableA("SOMMELIER_DEBUG", NULL, 0) > 0;
  if (!enabled) return;
  char line[1024];
  va_list ap;
  va_start(ap, format);
  int n = wvsprintfA(line + 16, format, ap);   // wsprintf stops at 1024 characters
  va_end(ap);
  (void)n;
  memcpy(line, "sommelier sapi: ", 16);
  OutputDebugStringA(line);
}

// ---- type information ----

static ITypeLib *g_typelib;
static struct {
  GUID guid;
  ITypeInfo *info;
} g_infos[24];
static CRITICAL_SECTION g_info_lock;

HRESULT typeinfo_get(REFGUID guid, ITypeInfo **out) {
  *out = NULL;
  HRESULT hr = S_OK;
  EnterCriticalSection(&g_info_lock);
  if (!g_typelib) {
    WCHAR path[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_module, path, MAX_PATH);
    hr = n && n < MAX_PATH ? LoadTypeLibEx(path, REGKIND_NONE, &g_typelib) : E_FAIL;
    if (FAILED(hr)) sapi_log("cannot load the type library: %#lx", hr);
  }
  if (SUCCEEDED(hr)) {
    unsigned i, room = sizeof g_infos / sizeof *g_infos;
    for (i = 0; i < room && g_infos[i].info; ++i)
      if (IsEqualGUID(&g_infos[i].guid, guid)) break;
    if (i < room && g_infos[i].info) {
      *out = g_infos[i].info;
      ITypeInfo_AddRef(*out);
    } else {
      hr = ITypeLib_GetTypeInfoOfGuid(g_typelib, guid, out);
      if (SUCCEEDED(hr) && i < room) {
        g_infos[i].guid = *guid;
        g_infos[i].info = *out;
        ITypeInfo_AddRef(*out);  // the cache's
      }
    }
  }
  LeaveCriticalSection(&g_info_lock);
  return hr;
}

HRESULT disp_GetTypeInfo(REFIID iid, UINT index, ITypeInfo **out) {
  if (!out) return E_POINTER;
  if (index != 0) return DISP_E_BADINDEX;
  return typeinfo_get(iid, out);
}

HRESULT disp_GetIDsOfNames(REFIID iid, LPOLESTR *names, UINT count, DISPID *ids) {
  ITypeInfo *ti;
  HRESULT hr = typeinfo_get(iid, &ti);
  if (FAILED(hr)) return hr;
  hr = ITypeInfo_GetIDsOfNames(ti, names, count, ids);
  ITypeInfo_Release(ti);
  return hr;
}

HRESULT disp_Invoke(REFIID iid, void *iface, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result,
                    EXCEPINFO *excep, UINT *arg_err) {
  ITypeInfo *ti;
  HRESULT hr = typeinfo_get(iid, &ti);
  if (FAILED(hr)) return hr;
  hr = ITypeInfo_Invoke(ti, iface, id, flags, params, result, excep, arg_err);
  ITypeInfo_Release(ti);
  return hr;
}

// ---- class factories ----

typedef HRESULT (*create_fn)(REFIID, void **);
typedef struct {
  IClassFactory IClassFactory_iface;
  const GUID *clsid;
  create_fn create;
} Factory;

static HRESULT WINAPI cf_QueryInterface(IClassFactory *iface, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory)) {
    *out = iface;
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI cf_AddRef(IClassFactory *iface) {
  (void)iface;
  return 2;
}
static ULONG WINAPI cf_Release(IClassFactory *iface) {
  (void)iface;
  return 1;
}
static HRESULT WINAPI cf_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out) {
  Factory *f = (Factory *)iface;
  if (!out) return E_POINTER;
  *out = NULL;
  if (outer) return CLASS_E_NOAGGREGATION;
  return f->create(riid, out);
}
static HRESULT WINAPI cf_LockServer(IClassFactory *iface, BOOL lock) {
  (void)iface;
  if (lock)
    module_lock();
  else
    module_unlock();
  return S_OK;
}
static const IClassFactoryVtbl cf_vtbl = {cf_QueryInterface, cf_AddRef, cf_Release, cf_CreateInstance,
                                          cf_LockServer};

// SAPI's own CLSIDs too: their InprocServer32 names this DLL (see DllRegisterServer).
static Factory g_factories[] = {
    {{(IClassFactoryVtbl *)&cf_vtbl}, &CLSID_SommelierVoice, voice_create},
    {{(IClassFactoryVtbl *)&cf_vtbl}, &CLSID_SommelierMemoryStream, memory_stream_create},
    {{(IClassFactoryVtbl *)&cf_vtbl}, &CLSID_SommelierFileStream, file_stream_create},
    {{(IClassFactoryVtbl *)&cf_vtbl}, &CLSID_SommelierEngine, engine_create},
    {{(IClassFactoryVtbl *)&cf_vtbl}, &CLSID_SpVoice, voice_create},
    {{(IClassFactoryVtbl *)&cf_vtbl}, &CLSID_SpMemoryStream, memory_stream_create},
    {{(IClassFactoryVtbl *)&cf_vtbl}, &CLSID_SpFileStream, file_stream_create},
};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  for (unsigned i = 0; i < sizeof g_factories / sizeof *g_factories; ++i)
    if (IsEqualCLSID(clsid, g_factories[i].clsid))
      return cf_QueryInterface(&g_factories[i].IClassFactory_iface, riid, out);
  return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) {
  return g_locks > 0 ? S_FALSE : S_OK;
}

// ---- registration ----
//
// Everything goes in the registry view of the regsvr32 that runs this: `sommelier bottle` runs the 64-bit one and
// the 32-bit one. HKLM\Software\Classes is what HKEY_CLASSES_ROOT shows.

static const WCHAR classes[] = L"Software\\Classes\\";
static const WCHAR voices_key[] = L"SOFTWARE\\Microsoft\\Speech\\Voices";
static const WCHAR tokens_key[] = L"SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens\\";
static const WCHAR token_root[] = L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens\\";
static const WCHAR winrt_classes[] = L"Software\\Microsoft\\WindowsRuntime\\ActivatableClassId\\";
static const WCHAR wine_onecore[] = L"C:\\windows\\system32\\windows.media.speech.dll";   // in both views
// OneCore's classes (onecore.c): Wine's speech synthesizer, and DataReader, which Wine does not have.
static const WCHAR *const g_winrt[] = {L"Windows.Media.SpeechSynthesis.SpeechSynthesizer",
                                       L"Windows.Storage.Streams.DataReader"};
static const WCHAR wine_sapi[] = L"C:\\windows\\system32\\Speech\\Common\\sapi.dll";   // in both views

// The voices: Sommelier's own (the Spoken Content voice), and stand-ins named after the usual Windows voices,
// which programs look for by name; voices.txt on the Mac says which Mac voice renders each.
static const struct {
  const WCHAR *key, *name, *description, *gender;
} g_voices[] = {
    {L"Sommelier", L"Sommelier", L"Sommelier", L"Female"},
    {L"TTS_MS_EN-US_DAVID_11.0", L"Microsoft David", L"Microsoft David - English (United States)", L"Male"},
    {L"TTS_MS_EN-US_ZIRA_11.0", L"Microsoft Zira", L"Microsoft Zira - English (United States)", L"Female"},
    {L"TTS_MS_EN-US_MARK_11.0", L"Microsoft Mark", L"Microsoft Mark - English (United States)", L"Male"},
};

static void wcat(WCHAR *dst, int room, const WCHAR *src) {
  int n = wstr_len(dst);
  while (*src && n < room - 1) dst[n++] = *src++;
  dst[n] = 0;
}

static LONG set_string(HKEY root, const WCHAR *path, const WCHAR *name, const WCHAR *value) {
  HKEY k;
  LONG rc = RegCreateKeyExW(root, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL);
  if (rc != ERROR_SUCCESS) return rc;
  rc = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)value, (DWORD)(wstr_len(value) + 1) * sizeof(WCHAR));
  RegCloseKey(k);
  return rc;
}

// "Software\Classes\CLSID\{...}" plus a tail.
static void clsid_path(WCHAR *out, int room, const GUID *clsid, const WCHAR *tail) {
  WCHAR g[40];
  StringFromGUID2(clsid, g, 40);
  out[0] = 0;
  wcat(out, room, classes);
  wcat(out, room, L"CLSID\\");
  wcat(out, room, g);
  if (tail) wcat(out, room, tail);
}

static LONG register_class(const GUID *clsid, const WCHAR *name, const WCHAR *dll) {
  WCHAR path[200];
  clsid_path(path, 200, clsid, NULL);
  LONG rc = set_string(HKEY_LOCAL_MACHINE, path, NULL, name);
  clsid_path(path, 200, clsid, L"\\InprocServer32");
  if (rc == ERROR_SUCCESS) rc = set_string(HKEY_LOCAL_MACHINE, path, NULL, dll);
  if (rc == ERROR_SUCCESS) rc = set_string(HKEY_LOCAL_MACHINE, path, L"ThreadingModel", L"Both");
  return rc;
}

static LONG treat_as(const GUID *clsid, const GUID *ours) {
  WCHAR path[200], g[40];
  clsid_path(path, 200, clsid, L"\\TreatAs");
  StringFromGUID2(ours, g, 40);
  return set_string(HKEY_LOCAL_MACHINE, path, NULL, g);
}

static LONG register_progid(const WCHAR *progid, const WCHAR *name, const GUID *clsid, const WCHAR *current) {
  WCHAR path[200], g[40];
  StringFromGUID2(clsid, g, 40);
  path[0] = 0;
  wcat(path, 200, classes);
  wcat(path, 200, progid);
  LONG rc = set_string(HKEY_LOCAL_MACHINE, path, NULL, name);
  wcat(path, 200, L"\\CLSID");
  if (rc == ERROR_SUCCESS) rc = set_string(HKEY_LOCAL_MACHINE, path, NULL, g);
  if (rc == ERROR_SUCCESS && current) {
    path[0] = 0;
    wcat(path, 200, classes);
    wcat(path, 200, progid);
    wcat(path, 200, L"\\CurVer");
    rc = set_string(HKEY_LOCAL_MACHINE, path, NULL, current);
  }
  return rc;
}

static LONG register_voice(unsigned i, const WCHAR *engine) {
  WCHAR path[200];
  path[0] = 0;
  wcat(path, 200, tokens_key);
  wcat(path, 200, g_voices[i].key);
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, path);   // nothing left from an earlier registration
  LONG rc = set_string(HKEY_LOCAL_MACHINE, path, NULL, g_voices[i].description);
  if (rc == ERROR_SUCCESS) rc = set_string(HKEY_LOCAL_MACHINE, path, L"409", g_voices[i].description);
  if (rc == ERROR_SUCCESS) rc = set_string(HKEY_LOCAL_MACHINE, path, L"CLSID", engine);
  wcat(path, 200, L"\\Attributes");
  const WCHAR *attrs[][2] = {
      {L"Name", g_voices[i].name},
      {L"Gender", g_voices[i].gender},
      {L"Age", L"Adult"},
      {L"Language", L"409"},
      {L"Vendor", i == 0 ? L"Sommelier" : L"Microsoft"},
  };
  for (unsigned a = 0; rc == ERROR_SUCCESS && a < sizeof attrs / sizeof *attrs; ++a)
    rc = set_string(HKEY_LOCAL_MACHINE, path, attrs[a][0], attrs[a][1]);
  return rc;
}

static void default_voice_id(WCHAR *out, int room) {
  out[0] = 0;
  wcat(out, room, token_root);
  wcat(out, room, g_voices[0].key);
}

static HRESULT register_typelib(const WCHAR *dll) {
  ITypeLib *lib;
  HRESULT hr = LoadTypeLibEx(dll, REGKIND_NONE, &lib);
  if (FAILED(hr)) return hr;
  hr = RegisterTypeLib(lib, (OLECHAR *)dll, NULL);
  ITypeLib_Release(lib);
  return hr;
}

HRESULT WINAPI DllRegisterServer(void) {
  WCHAR dll[MAX_PATH], engine[40], id[200];
  DWORD n = GetModuleFileNameW(g_module, dll, MAX_PATH);
  if (!n || n >= MAX_PATH) return E_FAIL;
  StringFromGUID2(&CLSID_SommelierEngine, engine, 40);
  LONG rc = register_class(&CLSID_SommelierVoice, L"Sommelier SpVoice", dll);
  if (rc == ERROR_SUCCESS) rc = register_class(&CLSID_SommelierMemoryStream, L"Sommelier SpMemoryStream", dll);
  if (rc == ERROR_SUCCESS) rc = register_class(&CLSID_SommelierFileStream, L"Sommelier SpFileStream", dll);
  if (rc == ERROR_SUCCESS) rc = register_class(&CLSID_SommelierEngine, L"Sommelier voice", dll);
  // Wine registers SpVoice and SpFileStream, and registers them again on every prefix update, which leaves TreatAs
  // alone. But Wine follows TreatAs only in CoCreateInstance, not in CoGetClassObject, which its VBScript uses: so
  // the classes' own InprocServer32 names this DLL too, until a prefix update puts Wine's back. It has no
  // SpMemoryStream at all, so that gets a registration of its own.
  if (rc == ERROR_SUCCESS) rc = treat_as(&CLSID_SpVoice, &CLSID_SommelierVoice);
  if (rc == ERROR_SUCCESS) rc = treat_as(&CLSID_SpFileStream, &CLSID_SommelierFileStream);
  if (rc == ERROR_SUCCESS) rc = register_class(&CLSID_SpVoice, L"Speech Voice", dll);
  if (rc == ERROR_SUCCESS) rc = register_class(&CLSID_SpFileStream, L"SpFileStream Class", dll);
  if (rc == ERROR_SUCCESS) rc = register_class(&CLSID_SpMemoryStream, L"SpMemoryStream Class", dll);
  if (rc == ERROR_SUCCESS) rc = treat_as(&CLSID_SpMemoryStream, &CLSID_SommelierMemoryStream);
  if (rc == ERROR_SUCCESS)
    rc = register_progid(L"SAPI.SpMemoryStream", L"SpMemoryStream Class", &CLSID_SpMemoryStream, L"SAPI.SpMemoryStream.1");
  if (rc == ERROR_SUCCESS) rc = register_progid(L"SAPI.SpMemoryStream.1", L"SpMemoryStream Class", &CLSID_SpMemoryStream, NULL);
  if (rc == ERROR_SUCCESS)
    rc = register_progid(L"SAPI.SpFileStream", L"SpFileStream Class", &CLSID_SpFileStream, L"SAPI.SpFileStream.1");
  if (rc == ERROR_SUCCESS) rc = register_progid(L"SAPI.SpFileStream.1", L"SpFileStream Class", &CLSID_SpFileStream, NULL);
  if (rc == ERROR_SUCCESS) rc = register_progid(L"SAPI.SpVoice", L"SpVoice Class", &CLSID_SpVoice, L"SAPI.SpVoice.1");
  if (rc == ERROR_SUCCESS) rc = register_progid(L"SAPI.SpVoice.1", L"SpVoice Class", &CLSID_SpVoice, NULL);
  for (unsigned i = 0; rc == ERROR_SUCCESS && i < sizeof g_voices / sizeof *g_voices; ++i) rc = register_voice(i, engine);
  // Wine's own token has no engine and no name: every Speak through it fails, and a voice listing stops at it.
  // Wine reads the default from DefaultDefaultTokenId only; System.Speech reads HKCU's DefaultTokenId.
  if (rc == ERROR_SUCCESS) {
    WCHAR wine[200];
    wine[0] = 0;
    wcat(wine, 200, tokens_key);
    wcat(wine, 200, L"Wine Default Voice");
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, wine);
    default_voice_id(id, 200);
    rc = set_string(HKEY_LOCAL_MACHINE, voices_key, L"DefaultDefaultTokenId", id);
  }
  if (rc == ERROR_SUCCESS) rc = set_string(HKEY_CURRENT_USER, L"Software\\Microsoft\\Speech\\Voices", L"DefaultTokenId", id);
  // OneCore: Wine looks a WinRT class up by its DllPath, one per registry view.
  for (unsigned i = 0; rc == ERROR_SUCCESS && i < sizeof g_winrt / sizeof *g_winrt; ++i) {
    WCHAR path[200];
    path[0] = 0;
    wcat(path, 200, winrt_classes);
    wcat(path, 200, g_winrt[i]);
    rc = set_string(HKEY_LOCAL_MACHINE, path, L"DllPath", dll);
    HKEY k;
    if (rc == ERROR_SUCCESS && RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
      DWORD zero = 0;   // in-process; any threading model
      RegSetValueExW(k, L"ActivationType", 0, REG_DWORD, (const BYTE *)&zero, sizeof zero);
      RegSetValueExW(k, L"Threading", 0, REG_DWORD, (const BYTE *)&zero, sizeof zero);
      RegCloseKey(k);
    }
  }
  if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);
  return register_typelib(dll);
}

static void delete_tree(HKEY root, const WCHAR *path) { RegDeleteTreeW(root, path); RegDeleteKeyW(root, path); }

// Remove a value when it is Sommelier's.
static void delete_if(HKEY root, const WCHAR *path, const WCHAR *name, const WCHAR *ours) {
  HKEY k;
  if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
  WCHAR v[200];
  DWORD type, size = sizeof v - sizeof(WCHAR);
  if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)v, &size) == ERROR_SUCCESS && type == REG_SZ) {
    v[size / sizeof(WCHAR)] = 0;
    if (wstr_ieq(v, ours)) RegDeleteValueW(k, name);
  }
  RegCloseKey(k);
}

HRESULT WINAPI DllUnregisterServer(void) {
  WCHAR path[200], g[40], id[200];
  const GUID *ours[] = {&CLSID_SommelierVoice, &CLSID_SommelierMemoryStream, &CLSID_SommelierFileStream,
                        &CLSID_SommelierEngine, &CLSID_SpMemoryStream};
  for (unsigned i = 0; i < sizeof ours / sizeof *ours; ++i) {
    clsid_path(path, 200, ours[i], NULL);
    delete_tree(HKEY_LOCAL_MACHINE, path);
  }
  // Wine's own classes go back to Wine's sapi.dll.
  const GUID *wine_classes[] = {&CLSID_SpVoice, &CLSID_SpFileStream};
  for (unsigned i = 0; i < sizeof wine_classes / sizeof *wine_classes; ++i) {
    WCHAR dll[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_module, dll, MAX_PATH);
    clsid_path(path, 200, wine_classes[i], L"\\InprocServer32");
    HKEY k;
    if (n && n < MAX_PATH && RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
      WCHAR v[MAX_PATH];
      DWORD type, size = sizeof v - sizeof(WCHAR);
      bool ours = RegQueryValueExW(k, NULL, NULL, &type, (BYTE *)v, &size) == ERROR_SUCCESS && type == REG_SZ &&
                  (v[size / sizeof(WCHAR)] = 0, wstr_ieq(v, dll));
      RegCloseKey(k);
      if (ours) set_string(HKEY_LOCAL_MACHINE, path, NULL, wine_sapi);
    }
  }
  StringFromGUID2(&CLSID_SommelierVoice, g, 40);
  clsid_path(path, 200, &CLSID_SpVoice, L"\\TreatAs");
  delete_if(HKEY_LOCAL_MACHINE, path, NULL, g);
  StringFromGUID2(&CLSID_SommelierFileStream, g, 40);
  clsid_path(path, 200, &CLSID_SpFileStream, L"\\TreatAs");
  delete_if(HKEY_LOCAL_MACHINE, path, NULL, g);
  const WCHAR *progids[] = {L"SAPI.SpMemoryStream", L"SAPI.SpMemoryStream.1"};
  for (unsigned i = 0; i < sizeof progids / sizeof *progids; ++i) {
    path[0] = 0;
    wcat(path, 200, classes);
    wcat(path, 200, progids[i]);
    delete_tree(HKEY_LOCAL_MACHINE, path);
  }
  for (unsigned i = 0; i < sizeof g_voices / sizeof *g_voices; ++i) {
    path[0] = 0;
    wcat(path, 200, tokens_key);
    wcat(path, 200, g_voices[i].key);
    delete_tree(HKEY_LOCAL_MACHINE, path);
  }
  default_voice_id(id, 200);
  delete_if(HKEY_LOCAL_MACHINE, voices_key, L"DefaultDefaultTokenId", id);
  delete_if(HKEY_CURRENT_USER, L"Software\\Microsoft\\Speech\\Voices", L"DefaultTokenId", id);
  UnRegisterTypeLib(&LIBID_SommelierSpeechLib, 5, 4, 0, sizeof(void *) == 8 ? SYS_WIN64 : SYS_WIN32);
  // OneCore: the synthesizer goes back to Wine's; DataReader, which Wine does not have, goes.
  {
    WCHAR dll[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_module, dll, MAX_PATH);
    for (unsigned i = 0; n && n < MAX_PATH && i < sizeof g_winrt / sizeof *g_winrt; ++i) {
      path[0] = 0;
      wcat(path, 200, winrt_classes);
      wcat(path, 200, g_winrt[i]);
      HKEY k;
      if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) continue;
      WCHAR v[MAX_PATH];
      DWORD type, size = sizeof v - sizeof(WCHAR);
      bool ours = RegQueryValueExW(k, L"DllPath", NULL, &type, (BYTE *)v, &size) == ERROR_SUCCESS && type == REG_SZ &&
                  (v[size / sizeof(WCHAR)] = 0, wstr_ieq(v, dll));
      RegCloseKey(k);
      if (!ours) continue;
      if (i == 0)
        set_string(HKEY_LOCAL_MACHINE, path, L"DllPath", wine_onecore);
      else
        delete_tree(HKEY_LOCAL_MACHINE, path);
    }
  }
  return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved) {
  switch (reason) {
    case DLL_PROCESS_ATTACH:
      g_module = instance;
      DisableThreadLibraryCalls(instance);
      InitializeCriticalSection(&g_info_lock);
      sml_attach();
      break;
    case DLL_PROCESS_DETACH:
      if (!reserved) voice_detach();
      sml_detach(reserved);
      break;
  }
  return TRUE;
}
