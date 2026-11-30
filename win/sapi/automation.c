// Automation objects around Wine's voice tokens, and a voice's status: Wine's own ISpeechObjectTokens cannot be
// reached through IDispatch at all, and its ISpeechObjectToken has only GetDescription (CLAUDE.md, SAPI).
#include "sapi_private.h"

// ---- one token ----

typedef struct {
  ISpeechObjectToken ISpeechObjectToken_iface;
  LONG ref;
  ISpObjectToken *token;
} TokenWrap;

static TokenWrap *from_token(ISpeechObjectToken *iface) { return (TokenWrap *)iface; }

static HRESULT WINAPI tw_QueryInterface(ISpeechObjectToken *iface, REFIID riid, void **out) {
  TokenWrap *t = from_token(iface);
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_ISpeechObjectToken)) {
    *out = iface;
    InterlockedIncrement(&t->ref);
    return S_OK;
  }
  if (IsEqualIID(riid, &IID_SommelierInnerToken) || IsEqualIID(riid, &IID_ISpObjectToken) ||
      IsEqualIID(riid, &IID_ISpDataKey)) {
    // The token itself, as SAPI's one object would answer; COM identity does not survive, which no caller tests.
    return ISpObjectToken_QueryInterface(t->token, IsEqualIID(riid, &IID_SommelierInnerToken) ? &IID_ISpObjectToken : riid, out);
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI tw_AddRef(ISpeechObjectToken *iface) { return InterlockedIncrement(&from_token(iface)->ref); }
static ULONG WINAPI tw_Release(ISpeechObjectToken *iface) {
  TokenWrap *t = from_token(iface);
  LONG r = InterlockedDecrement(&t->ref);
  if (!r) {
    ISpObjectToken_Release(t->token);
    mem_free(t);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI tw_GetTypeInfoCount(ISpeechObjectToken *iface, UINT *n) {
  (void)iface;
  *n = 1;
  return S_OK;
}
static HRESULT WINAPI tw_GetTypeInfo(ISpeechObjectToken *iface, UINT i, LCID lcid, ITypeInfo **ti) {
  (void)iface;
  (void)lcid;
  return disp_GetTypeInfo(&IID_ISpeechObjectToken, i, ti);
}
static HRESULT WINAPI tw_GetIDsOfNames(ISpeechObjectToken *iface, REFIID riid, LPOLESTR *names, UINT n, LCID lcid,
                                       DISPID *ids) {
  (void)iface;
  (void)riid;
  (void)lcid;
  return disp_GetIDsOfNames(&IID_ISpeechObjectToken, names, n, ids);
}
static HRESULT WINAPI tw_Invoke(ISpeechObjectToken *iface, DISPID id, REFIID riid, LCID lcid, WORD flags,
                                DISPPARAMS *p, VARIANT *r, EXCEPINFO *e, UINT *a) {
  (void)riid;
  (void)lcid;
  return disp_Invoke(&IID_ISpeechObjectToken, iface, id, flags, p, r, e, a);
}

static HRESULT bstr_from_comem(WCHAR *s, BSTR *out) {
  *out = SysAllocString(s);
  CoTaskMemFree(s);
  return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI tw_get_Id(ISpeechObjectToken *iface, BSTR *id) {
  WCHAR *s = NULL;
  if (!id) return E_POINTER;
  HRESULT hr = ISpObjectToken_GetId(from_token(iface)->token, &s);
  return SUCCEEDED(hr) ? bstr_from_comem(s, id) : hr;
}
static HRESULT WINAPI tw_get_DataKey(ISpeechObjectToken *iface, ISpeechDataKey **key) {
  (void)iface;
  *key = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI tw_get_Category(ISpeechObjectToken *iface, ISpeechObjectTokenCategory **cat) {
  (void)iface;
  *cat = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI tw_GetDescription(ISpeechObjectToken *iface, LONG locale, BSTR *desc) {
  TokenWrap *t = from_token(iface);
  if (!desc) return E_POINTER;
  WCHAR lang[8], *s = NULL;
  LANGID id = LANGIDFROMLCID(locale ? (LCID)locale : GetUserDefaultLCID());
  wsprintfW(lang, L"%X", id);
  HRESULT hr = ISpObjectToken_GetStringValue(t->token, lang, &s);
  if (FAILED(hr)) hr = ISpObjectToken_GetStringValue(t->token, NULL, &s);
  return SUCCEEDED(hr) ? bstr_from_comem(s, desc) : hr;
}
static HRESULT WINAPI tw_SetId(ISpeechObjectToken *iface, BSTR id, BSTR cat, VARIANT_BOOL create) {
  (void)iface;
  (void)id;
  (void)cat;
  (void)create;
  return E_NOTIMPL;
}
static HRESULT WINAPI tw_GetAttribute(ISpeechObjectToken *iface, BSTR name, BSTR *value) {
  WCHAR *s = NULL;
  if (!value) return E_POINTER;
  HRESULT hr = token_attribute(from_token(iface)->token, name, &s);
  return SUCCEEDED(hr) ? bstr_from_comem(s, value) : hr;
}
static HRESULT WINAPI tw_CreateInstance(ISpeechObjectToken *iface, IUnknown *outer, SpeechTokenContext ctx,
                                        IUnknown **object) {
  return ISpObjectToken_CreateInstance(from_token(iface)->token, outer, (DWORD)ctx, &IID_IUnknown, (void **)object);
}
static HRESULT WINAPI tw_Remove(ISpeechObjectToken *iface, BSTR clsid) {
  (void)iface;
  (void)clsid;
  return E_NOTIMPL;
}
static HRESULT WINAPI tw_GetStorageFileName(ISpeechObjectToken *iface, BSTR clsid, BSTR key, BSTR name,
                                            SpeechTokenShellFolder folder, BSTR *path) {
  (void)iface;
  (void)clsid;
  (void)key;
  (void)name;
  (void)folder;
  *path = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI tw_RemoveStorageFileName(ISpeechObjectToken *iface, BSTR clsid, BSTR key, VARIANT_BOOL del) {
  (void)iface;
  (void)clsid;
  (void)key;
  (void)del;
  return E_NOTIMPL;
}
static HRESULT WINAPI tw_IsUISupported(ISpeechObjectToken *iface, const BSTR type, const VARIANT *extra,
                                       IUnknown *object, VARIANT_BOOL *supported) {
  (void)iface;
  (void)type;
  (void)extra;
  (void)object;
  if (supported) *supported = VARIANT_FALSE;
  return S_OK;
}
static HRESULT WINAPI tw_DisplayUI(ISpeechObjectToken *iface, LONG hwnd, BSTR title, const BSTR type,
                                   const VARIANT *extra, IUnknown *object) {
  (void)iface;
  (void)hwnd;
  (void)title;
  (void)type;
  (void)extra;
  (void)object;
  return S_OK;
}
static HRESULT WINAPI tw_MatchesAttributes(ISpeechObjectToken *iface, BSTR attrs, VARIANT_BOOL *matches) {
  BOOL m = FALSE;
  if (!matches) return E_POINTER;
  HRESULT hr = ISpObjectToken_MatchesAttributes(from_token(iface)->token, attrs, &m);
  *matches = SUCCEEDED(hr) && m ? VARIANT_TRUE : VARIANT_FALSE;
  return SUCCEEDED(hr) ? S_OK : hr;
}

static const ISpeechObjectTokenVtbl tw_vtbl = {
    tw_QueryInterface, tw_AddRef, tw_Release, tw_GetTypeInfoCount, tw_GetTypeInfo, tw_GetIDsOfNames, tw_Invoke,
    tw_get_Id, tw_get_DataKey, tw_get_Category, tw_GetDescription, tw_SetId, tw_GetAttribute, tw_CreateInstance,
    tw_Remove, tw_GetStorageFileName, tw_RemoveStorageFileName, tw_IsUISupported, tw_DisplayUI, tw_MatchesAttributes,
};

HRESULT token_wrap(ISpObjectToken *token, ISpeechObjectToken **out) {
  if (!out) return E_POINTER;
  *out = NULL;
  if (!token) return S_OK;   // Nothing, in automation
  TokenWrap *t = mem_zalloc(sizeof *t);
  if (!t) return E_OUTOFMEMORY;
  t->ISpeechObjectToken_iface.lpVtbl = (ISpeechObjectTokenVtbl *)&tw_vtbl;
  t->ref = 1;
  t->token = token;
  ISpObjectToken_AddRef(token);
  module_lock();
  *out = &t->ISpeechObjectToken_iface;
  return S_OK;
}

ISpObjectToken *token_unwrap(IUnknown *any) {
  ISpObjectToken *token = NULL;
  if (!any) return NULL;
  if (SUCCEEDED(IUnknown_QueryInterface(any, &IID_SommelierInnerToken, (void **)&token))) return token;
  if (SUCCEEDED(IUnknown_QueryInterface(any, &IID_ISpObjectToken, (void **)&token))) return token;
  return NULL;
}

HRESULT token_attribute(ISpObjectToken *token, const WCHAR *name, WCHAR **value) {
  ISpDataKey *attrs = NULL;
  *value = NULL;
  HRESULT hr = ISpObjectToken_OpenKey(token, L"Attributes", &attrs);
  if (FAILED(hr)) return hr;
  hr = ISpDataKey_GetStringValue(attrs, name, value);
  ISpDataKey_Release(attrs);
  return hr;
}

bool token_has_engine(ISpObjectToken *token) {
  WCHAR *clsid = NULL;
  HRESULT hr = ISpObjectToken_GetStringValue(token, L"CLSID", &clsid);
  bool has = SUCCEEDED(hr) && clsid && clsid[0];
  CoTaskMemFree(clsid);
  return has;
}

// ---- a list of tokens ----

typedef struct {
  ISpeechObjectTokens ISpeechObjectTokens_iface;
  LONG ref;
  ULONG count;
  ISpObjectToken **items;
} Tokens;

typedef struct {
  IEnumVARIANT IEnumVARIANT_iface;
  LONG ref;
  Tokens *list;
  ULONG at;
} TokenEnum;

static Tokens *from_tokens(ISpeechObjectTokens *iface) { return (Tokens *)iface; }

static HRESULT WINAPI tl_QueryInterface(ISpeechObjectTokens *iface, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_ISpeechObjectTokens)) {
    *out = iface;
    InterlockedIncrement(&from_tokens(iface)->ref);
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI tl_AddRef(ISpeechObjectTokens *iface) { return InterlockedIncrement(&from_tokens(iface)->ref); }
static ULONG WINAPI tl_Release(ISpeechObjectTokens *iface) {
  Tokens *t = from_tokens(iface);
  LONG r = InterlockedDecrement(&t->ref);
  if (!r) {
    for (ULONG i = 0; i < t->count; ++i) ISpObjectToken_Release(t->items[i]);
    mem_free(t->items);
    mem_free(t);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI tl_GetTypeInfoCount(ISpeechObjectTokens *iface, UINT *n) {
  (void)iface;
  *n = 1;
  return S_OK;
}
static HRESULT WINAPI tl_GetTypeInfo(ISpeechObjectTokens *iface, UINT i, LCID lcid, ITypeInfo **ti) {
  (void)iface;
  (void)lcid;
  return disp_GetTypeInfo(&IID_ISpeechObjectTokens, i, ti);
}
static HRESULT WINAPI tl_GetIDsOfNames(ISpeechObjectTokens *iface, REFIID riid, LPOLESTR *names, UINT n, LCID lcid,
                                       DISPID *ids) {
  (void)iface;
  (void)riid;
  (void)lcid;
  return disp_GetIDsOfNames(&IID_ISpeechObjectTokens, names, n, ids);
}
static HRESULT WINAPI tl_Invoke(ISpeechObjectTokens *iface, DISPID id, REFIID riid, LCID lcid, WORD flags,
                                DISPPARAMS *p, VARIANT *r, EXCEPINFO *e, UINT *a) {
  (void)riid;
  (void)lcid;
  return disp_Invoke(&IID_ISpeechObjectTokens, iface, id, flags, p, r, e, a);
}
static HRESULT WINAPI tl_get_Count(ISpeechObjectTokens *iface, LONG *count) {
  if (!count) return E_POINTER;
  *count = (LONG)from_tokens(iface)->count;
  return S_OK;
}
static HRESULT WINAPI tl_Item(ISpeechObjectTokens *iface, LONG index, ISpeechObjectToken **token) {
  Tokens *t = from_tokens(iface);
  if (!token) return E_POINTER;
  *token = NULL;
  if (index < 0 || (ULONG)index >= t->count) return E_INVALIDARG;
  return token_wrap(t->items[index], token);
}

static HRESULT WINAPI te_QueryInterface(IEnumVARIANT *iface, REFIID riid, void **out) {
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IEnumVARIANT)) {
    *out = iface;
    InterlockedIncrement(&((TokenEnum *)iface)->ref);
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI te_AddRef(IEnumVARIANT *iface) { return InterlockedIncrement(&((TokenEnum *)iface)->ref); }
static ULONG WINAPI te_Release(IEnumVARIANT *iface) {
  TokenEnum *e = (TokenEnum *)iface;
  LONG r = InterlockedDecrement(&e->ref);
  if (!r) {
    tl_Release(&e->list->ISpeechObjectTokens_iface);
    mem_free(e);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI te_Next(IEnumVARIANT *iface, ULONG n, VARIANT *v, ULONG *fetched) {
  TokenEnum *e = (TokenEnum *)iface;
  ULONG got = 0;
  for (; got < n && e->at < e->list->count; ++got, ++e->at) {
    ISpeechObjectToken *t;
    VariantInit(&v[got]);
    if (FAILED(token_wrap(e->list->items[e->at], &t))) break;
    V_VT(&v[got]) = VT_DISPATCH;
    V_DISPATCH(&v[got]) = (IDispatch *)t;
  }
  if (fetched) *fetched = got;
  return got == n ? S_OK : S_FALSE;
}
static HRESULT WINAPI te_Skip(IEnumVARIANT *iface, ULONG n) {
  TokenEnum *e = (TokenEnum *)iface;
  ULONG left = e->list->count - e->at;
  e->at += n < left ? n : left;
  return n <= left ? S_OK : S_FALSE;
}
static HRESULT WINAPI te_Reset(IEnumVARIANT *iface) {
  ((TokenEnum *)iface)->at = 0;
  return S_OK;
}
static HRESULT make_enum(Tokens *list, ULONG at, IEnumVARIANT **out);
static HRESULT WINAPI te_Clone(IEnumVARIANT *iface, IEnumVARIANT **out) {
  TokenEnum *e = (TokenEnum *)iface;
  return make_enum(e->list, e->at, out);
}
static const IEnumVARIANTVtbl te_vtbl = {te_QueryInterface, te_AddRef, te_Release, te_Next, te_Skip, te_Reset, te_Clone};

static HRESULT make_enum(Tokens *list, ULONG at, IEnumVARIANT **out) {
  TokenEnum *e = mem_zalloc(sizeof *e);
  if (!e) return E_OUTOFMEMORY;
  e->IEnumVARIANT_iface.lpVtbl = (IEnumVARIANTVtbl *)&te_vtbl;
  e->ref = 1;
  e->list = list;
  e->at = at;
  tl_AddRef(&list->ISpeechObjectTokens_iface);
  module_lock();
  *out = &e->IEnumVARIANT_iface;
  return S_OK;
}

static HRESULT WINAPI tl_get__NewEnum(ISpeechObjectTokens *iface, IUnknown **out) {
  if (!out) return E_POINTER;
  return make_enum(from_tokens(iface), 0, (IEnumVARIANT **)out);
}

static const ISpeechObjectTokensVtbl tl_vtbl = {
    tl_QueryInterface, tl_AddRef, tl_Release, tl_GetTypeInfoCount, tl_GetTypeInfo, tl_GetIDsOfNames, tl_Invoke,
    tl_get_Count, tl_Item, tl_get__NewEnum,
};

static HRESULT open_category(const WCHAR *category, ISpObjectTokenCategory **out) {
  HRESULT hr = CoCreateInstance(&CLSID_SpObjectTokenCategory, NULL, CLSCTX_INPROC_SERVER, &IID_ISpObjectTokenCategory,
                                (void **)out);
  if (FAILED(hr)) return hr;
  hr = ISpObjectTokenCategory_SetId(*out, category, FALSE);
  if (FAILED(hr)) {
    ISpObjectTokenCategory_Release(*out);
    *out = NULL;
  }
  return hr;
}

HRESULT category_tokens(const WCHAR *category, const WCHAR *required, const WCHAR *optional, bool voices_only,
                        ISpeechObjectTokens **out) {
  ISpObjectTokenCategory *cat;
  IEnumSpObjectTokens *en = NULL;
  if (!out) return E_POINTER;
  *out = NULL;
  HRESULT hr = open_category(category, &cat);
  if (FAILED(hr)) return hr;
  hr = ISpObjectTokenCategory_EnumTokens(cat, required && required[0] ? required : NULL,
                                         optional && optional[0] ? optional : NULL, &en);
  ISpObjectTokenCategory_Release(cat);
  if (FAILED(hr)) return hr;
  Tokens *t = mem_zalloc(sizeof *t);
  ULONG n = 0;
  if (t) IEnumSpObjectTokens_GetCount(en, &n);
  if (t) t->items = mem_zalloc(sizeof *t->items * (n + 1));
  if (!t || !t->items) {
    if (t) mem_free(t);
    IEnumSpObjectTokens_Release(en);
    return E_OUTOFMEMORY;
  }
  ISpObjectToken *token;
  while (t->count < n && IEnumSpObjectTokens_Next(en, 1, &token, NULL) == S_OK) {
    if (voices_only && !token_has_engine(token))
      ISpObjectToken_Release(token);
    else
      t->items[t->count++] = token;
  }
  IEnumSpObjectTokens_Release(en);
  t->ISpeechObjectTokens_iface.lpVtbl = (ISpeechObjectTokensVtbl *)&tl_vtbl;
  t->ref = 1;
  module_lock();
  *out = &t->ISpeechObjectTokens_iface;
  return S_OK;
}

HRESULT category_default(const WCHAR *category, bool voices_only, ISpObjectToken **out) {
  ISpObjectTokenCategory *cat;
  WCHAR *id = NULL;
  *out = NULL;
  HRESULT hr = open_category(category, &cat);
  if (FAILED(hr)) return hr;
  hr = ISpObjectTokenCategory_GetDefaultTokenId(cat, &id);
  ISpObjectTokenCategory_Release(cat);
  if (SUCCEEDED(hr)) {
    hr = CoCreateInstance(&CLSID_SpObjectToken, NULL, CLSCTX_INPROC_SERVER, &IID_ISpObjectToken, (void **)out);
    if (SUCCEEDED(hr)) {
      hr = ISpObjectToken_SetId(*out, NULL, id, FALSE);
      if (FAILED(hr)) {
        ISpObjectToken_Release(*out);
        *out = NULL;
      }
    }
    CoTaskMemFree(id);
  }
  if (SUCCEEDED(hr) && (!voices_only || token_has_engine(*out))) return S_OK;
  // No default, or one that cannot speak (a prefix update puts Wine's back): the first voice that can.
  if (*out) {
    ISpObjectToken_Release(*out);
    *out = NULL;
  }
  ISpeechObjectTokens *list;
  hr = category_tokens(category, NULL, NULL, voices_only, &list);
  if (FAILED(hr)) return hr;
  Tokens *t = from_tokens(list);
  if (t->count > 0) {
    *out = t->items[0];
    ISpObjectToken_AddRef(*out);
  }
  tl_Release(list);
  return *out ? S_OK : SPERR_NOT_FOUND;
}

WCHAR *voice_name_for(ISpObjectToken *token) {
  WCHAR *name = NULL;
  if (!token) return wstr_dup(L"", 0);
  if (FAILED(token_attribute(token, L"Name", &name)) || !name) {
    name = NULL;
    ISpObjectToken_GetStringValue(token, NULL, &name);
  }
  WCHAR *copy = wstr_dup(name && !wstr_ieq(name, L"Sommelier") ? name : L"", -1);
  CoTaskMemFree(name);
  return copy;
}

// ---- a voice's status, as it was when asked ----

typedef struct {
  ISpeechVoiceStatus ISpeechVoiceStatus_iface;
  LONG ref;
  SPVOICESTATUS status;
  BSTR bookmark;
} Status;

static Status *from_status(ISpeechVoiceStatus *iface) { return (Status *)iface; }

static HRESULT WINAPI st_QueryInterface(ISpeechVoiceStatus *iface, REFIID riid, void **out) {
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_ISpeechVoiceStatus)) {
    *out = iface;
    InterlockedIncrement(&from_status(iface)->ref);
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI st_AddRef(ISpeechVoiceStatus *iface) { return InterlockedIncrement(&from_status(iface)->ref); }
static ULONG WINAPI st_Release(ISpeechVoiceStatus *iface) {
  Status *s = from_status(iface);
  LONG r = InterlockedDecrement(&s->ref);
  if (!r) {
    SysFreeString(s->bookmark);
    mem_free(s);
    module_unlock();
  }
  return r;
}
static HRESULT WINAPI st_GetTypeInfoCount(ISpeechVoiceStatus *iface, UINT *n) {
  (void)iface;
  *n = 1;
  return S_OK;
}
static HRESULT WINAPI st_GetTypeInfo(ISpeechVoiceStatus *iface, UINT i, LCID lcid, ITypeInfo **ti) {
  (void)iface;
  (void)lcid;
  return disp_GetTypeInfo(&IID_ISpeechVoiceStatus, i, ti);
}
static HRESULT WINAPI st_GetIDsOfNames(ISpeechVoiceStatus *iface, REFIID riid, LPOLESTR *names, UINT n, LCID lcid,
                                       DISPID *ids) {
  (void)iface;
  (void)riid;
  (void)lcid;
  return disp_GetIDsOfNames(&IID_ISpeechVoiceStatus, names, n, ids);
}
static HRESULT WINAPI st_Invoke(ISpeechVoiceStatus *iface, DISPID id, REFIID riid, LCID lcid, WORD flags,
                                DISPPARAMS *p, VARIANT *r, EXCEPINFO *e, UINT *a) {
  (void)riid;
  (void)lcid;
  return disp_Invoke(&IID_ISpeechVoiceStatus, iface, id, flags, p, r, e, a);
}
#define STATUS_LONG(name, field)                                                \
  static HRESULT WINAPI st_get_##name(ISpeechVoiceStatus *iface, LONG *v) {     \
    if (!v) return E_POINTER;                                                   \
    *v = (LONG)from_status(iface)->status.field;                               \
    return S_OK;                                                                \
  }
STATUS_LONG(CurrentStreamNumber, ulCurrentStream)
STATUS_LONG(LastStreamNumberQueued, ulLastStreamQueued)
STATUS_LONG(LastHResult, hrLastResult)
STATUS_LONG(InputWordPosition, ulInputWordPos)
STATUS_LONG(InputWordLength, ulInputWordLen)
STATUS_LONG(InputSentencePosition, ulInputSentPos)
STATUS_LONG(InputSentenceLength, ulInputSentLen)
STATUS_LONG(LastBookmarkId, lBookmarkId)
static HRESULT WINAPI st_get_RunningState(ISpeechVoiceStatus *iface, SpeechRunState *v) {
  if (!v) return E_POINTER;
  *v = (SpeechRunState)from_status(iface)->status.dwRunningState;
  return S_OK;
}
static HRESULT WINAPI st_get_LastBookmark(ISpeechVoiceStatus *iface, BSTR *v) {
  if (!v) return E_POINTER;
  Status *s = from_status(iface);
  *v = SysAllocString(s->bookmark ? s->bookmark : L"");
  return *v ? S_OK : E_OUTOFMEMORY;
}
static HRESULT WINAPI st_get_PhonemeId(ISpeechVoiceStatus *iface, short *v) {
  if (!v) return E_POINTER;
  *v = (short)from_status(iface)->status.PhonemeId;
  return S_OK;
}
static HRESULT WINAPI st_get_VisemeId(ISpeechVoiceStatus *iface, short *v) {
  if (!v) return E_POINTER;
  *v = (short)from_status(iface)->status.VisemeId;
  return S_OK;
}
static const ISpeechVoiceStatusVtbl st_vtbl = {
    st_QueryInterface, st_AddRef, st_Release, st_GetTypeInfoCount, st_GetTypeInfo, st_GetIDsOfNames, st_Invoke,
    st_get_CurrentStreamNumber, st_get_LastStreamNumberQueued, st_get_LastHResult, st_get_RunningState,
    st_get_InputWordPosition, st_get_InputWordLength, st_get_InputSentencePosition, st_get_InputSentenceLength,
    st_get_LastBookmark, st_get_LastBookmarkId, st_get_PhonemeId, st_get_VisemeId,
};

HRESULT voice_status_create(const SPVOICESTATUS *status, const WCHAR *bookmark, ISpeechVoiceStatus **out) {
  if (!out) return E_POINTER;
  Status *s = mem_zalloc(sizeof *s);
  if (!s) return E_OUTOFMEMORY;
  s->ISpeechVoiceStatus_iface.lpVtbl = (ISpeechVoiceStatusVtbl *)&st_vtbl;
  s->ref = 1;
  s->status = *status;
  s->bookmark = bookmark ? SysAllocString(bookmark) : NULL;
  module_lock();
  *out = &s->ISpeechVoiceStatus_iface;
  return S_OK;
}
