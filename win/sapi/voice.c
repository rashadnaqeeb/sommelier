// SpVoice, in place of Wine's: ISpVoice for C++, the dual ISpeechVoice for automation (VB6, VBScript, pywin32),
// and _ISpeechVoiceEvents through a connection point (VB6 WithEvents).
//
// Each voice has a thread that takes its Speak calls in order. Speech to the default output goes to the helper as
// text and the thread waits until the helper says it is over (sml_said), so a synchronous Speak, WaitUntilDone,
// the running state and the end-of-stream event mean what a game expects. Speech to a stream is rendered by the
// helper in the stream's format and written into it. A purge or skip stops the line under way.
//
// Events: StartStream and EndStream for each Speak, as SPEVENTs for ISpEventSource and as _ISpeechVoiceEvents
// calls. Sinks in a single-threaded apartment (VB6, VBScript, pywin32 by default) are called on the thread that
// connected them, when it next reads its messages, as SAPI does; sinks in the multithreaded apartment are called
// from the voice's thread. C++ notification callbacks likewise run on the thread that set them.
#include "sapi_private.h"

#define WM_SOMMELIER_NOTIFY (WM_APP + 0x51)   // run the C++ notification callback
#define WM_SOMMELIER_EVENTS (WM_APP + 0x52)   // deliver queued automation events
#define MAX_EVENTS 64
#define MAX_SINKS 8
#define SPEI_START_ 1   // SPEI_START_INPUT_STREAM
#define SPEI_END_ 2     // SPEI_END_INPUT_STREAM
#define DEFAULT_INTEREST (SPFEI(SPEI_START_) | SPFEI(SPEI_END_))
#define DEFAULT_AUTOMATION_INTEREST (SVEAllEvents & ~SVEAudioLevel)

typedef struct Item {
  struct Item *next;
  WCHAR *text;        // what to say, or NULL for a SpeakStream
  IStream *source;    // SpeakStream's stream
  ULONG stream;       // the stream number Speak returned
  HANDLE done;        // a synchronous Speak waits on this; the waiter owns it
} Item;

typedef struct {
  DISPID id;
  ULONG stream;
  ULONGLONG position;
} AutoEvent;

typedef enum { NOTIFY_NONE, NOTIFY_SINK, NOTIFY_WINDOW, NOTIFY_CALLBACK, NOTIFY_INTERFACE, NOTIFY_EVENT } NotifyKind;

typedef struct Voice {
  ISpVoice ISpVoice_iface;
  ISpeechVoice ISpeechVoice_iface;
  IConnectionPointContainer IConnectionPointContainer_iface;
  IConnectionPoint IConnectionPoint_iface;
  IProvideClassInfo2 IProvideClassInfo2_iface;
  LONG ref;
  IUnknown *ftm;                  // the free-threaded marshaler: a voice is used from any apartment as it is
  CRITICAL_SECTION cs;

  ISpObjectToken *voice;          // NULL until needed, then the default voice
  WCHAR *voice_name;              // what the helper renders with
  ISpStreamFormat *out_stream;    // NULL for the default output
  ISpeechBaseStream *out_speech;  // the same stream as automation gave it, to give back
  ISpObjectToken *out_token;      // an audio output chosen by token (still the default output)
  ISpStreamFormat *default_audio; // Wine's SpMMAudioOut, for GetOutputStream on the default output
  LONG rate;
  USHORT volume;
  SPVPRIORITY priority;
  SPEVENTENUM alert;
  ULONG sync_timeout;
  BOOL allow_format_changes;

  Item *head, *tail;
  bool busy;                      // the thread has an item
  ULONG last_queued, current_stream;
  HRESULT last_hr;
  bool paused, quit, orphaned;
  volatile LONG generation;       // bumped by a purge or skip: the item under way stops
  HANDLE wake;                    // auto-reset: something for the thread to do
  HANDLE idle;                    // manual-reset: nothing queued or under way (SpeakCompleteEvent)
  HANDLE thread;
  DWORD thread_id;

  ULONGLONG interest, queued_interest;
  SPEVENT events[MAX_EVENTS];
  ULONG event_first, event_count;
  NotifyKind notify;
  ISpNotifySink *notify_sink;
  HWND notify_hwnd;
  UINT notify_msg;
  WPARAM notify_wp;
  LPARAM notify_lp;
  void *notify_callback;          // SPNOTIFYCALLBACK or ISpNotifyCallback
  HANDLE notify_event;
  HWND callback_window;           // ours, on the thread that set a callback

  LONG auto_interest;             // SpeechVoiceEvents
  struct {
    IDispatch *sink;
    DWORD cookie;
  } sinks[MAX_SINKS];
  DWORD next_cookie;
  AutoEvent auto_events[MAX_EVENTS];
  ULONG auto_first, auto_count;
  HWND auto_window;               // ours, on the thread that connected the first apartment-threaded sink
  bool auto_direct;               // the sinks live in the multithreaded apartment
} Voice;

static Voice *from_sp(ISpVoice *iface) { return CONTAINING_RECORD(iface, Voice, ISpVoice_iface); }
static Voice *from_auto(ISpeechVoice *iface) { return CONTAINING_RECORD(iface, Voice, ISpeechVoice_iface); }
static Voice *from_cpc(IConnectionPointContainer *iface) {
  return CONTAINING_RECORD(iface, Voice, IConnectionPointContainer_iface);
}
static Voice *from_cp(IConnectionPoint *iface) { return CONTAINING_RECORD(iface, Voice, IConnectionPoint_iface); }
static Voice *from_pci(IProvideClassInfo2 *iface) { return CONTAINING_RECORD(iface, Voice, IProvideClassInfo2_iface); }

static ULONG voice_release(Voice *v);

// ---- our windows: notification callbacks and automation events, on the thread that asked for them ----

static CRITICAL_SECTION g_window_lock;
static ATOM g_window_class;
static INIT_ONCE g_window_once = INIT_ONCE_STATIC_INIT;

static void call_callback(Voice *v);
static void drain_automation(Voice *v);

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_SOMMELIER_NOTIFY || msg == WM_SOMMELIER_EVENTS) {
    // A reference only while the voice still has one: once its count has reached 0 it is being torn down on
    // another thread, which takes it off this window under the same lock before freeing it.
    EnterCriticalSection(&g_window_lock);
    Voice *v = (Voice *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (v) {
      LONG r = v->ref;
      while (r > 0 && InterlockedCompareExchange(&v->ref, r + 1, r) != r) r = v->ref;
      if (r <= 0) v = NULL;
    }
    LeaveCriticalSection(&g_window_lock);
    if (v) {
      if (msg == WM_SOMMELIER_NOTIFY)
        call_callback(v);
      else
        drain_automation(v);
      voice_release(v);
    }
    return 0;
  }
  if (msg == WM_CLOSE) {
    DestroyWindow(hwnd);
    return 0;
  }
  if (msg == WM_NCDESTROY) module_unlock();
  return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL CALLBACK window_init(INIT_ONCE *once, void *param, void **context) {
  (void)once;
  (void)param;
  (void)context;
  InitializeCriticalSection(&g_window_lock);
  WNDCLASSW wc = {0};
  wc.lpfnWndProc = window_proc;
  wc.hInstance = g_module;
  wc.lpszClassName = L"SommelierSapiNotify";
  g_window_class = RegisterClassW(&wc);
  return TRUE;
}

// From DllMain when the DLL is unloaded (FreeLibrary): a class outlives its DLL otherwise, and the next load could
// not register it again. No window is left by then (each holds a module lock).
void voice_detach(void) {
  if (g_window_class) {
    UnregisterClassW(L"SommelierSapiNotify", g_module);
    DeleteCriticalSection(&g_window_lock);
  }
}

static HWND make_window(Voice *v) {
  InitOnceExecuteOnce(&g_window_once, window_init, NULL, NULL);
  if (!g_window_class) return NULL;
  HWND hwnd = CreateWindowExW(0, L"SommelierSapiNotify", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, g_module, NULL);
  if (!hwnd) return NULL;
  module_lock();   // until WM_NCDESTROY: the DLL must stay while its window does
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)v);
  return hwnd;
}

static void drop_window(HWND hwnd) {
  if (!hwnd) return;
  EnterCriticalSection(&g_window_lock);
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
  LeaveCriticalSection(&g_window_lock);
  if (GetWindowThreadProcessId(hwnd, NULL) == GetCurrentThreadId())
    DestroyWindow(hwnd);
  else
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

// ---- events ----

static void signal_notify(Voice *v) {
  EnterCriticalSection(&v->cs);
  NotifyKind kind = v->notify;
  ISpNotifySink *sink = v->notify_sink;
  if (sink) ISpNotifySink_AddRef(sink);
  HWND hwnd = kind == NOTIFY_WINDOW ? v->notify_hwnd : v->callback_window;
  UINT msg = v->notify_msg;
  WPARAM wp = v->notify_wp;
  LPARAM lp = v->notify_lp;
  HANDLE event = v->notify_event;
  LeaveCriticalSection(&v->cs);
  switch (kind) {
    case NOTIFY_SINK:
      if (sink) ISpNotifySink_Notify(sink);
      break;
    case NOTIFY_WINDOW:
      PostMessageW(hwnd, msg, wp, lp);
      break;
    case NOTIFY_CALLBACK:
    case NOTIFY_INTERFACE:
      PostMessageW(hwnd, WM_SOMMELIER_NOTIFY, 0, 0);
      break;
    case NOTIFY_EVENT:
      SetEvent(event);
      break;
    default:
      break;
  }
  if (sink) ISpNotifySink_Release(sink);
}

typedef void(WINAPI *notify_fn)(WPARAM, LPARAM);
typedef HRESULT(STDMETHODCALLTYPE *notify_method)(void *, WPARAM, LPARAM);

static void call_callback(Voice *v) {
  EnterCriticalSection(&v->cs);
  NotifyKind kind = v->notify;
  void *callback = v->notify_callback;
  WPARAM wp = v->notify_wp;
  LPARAM lp = v->notify_lp;
  LeaveCriticalSection(&v->cs);
  if (kind == NOTIFY_CALLBACK && callback) {
    ((notify_fn)callback)(wp, lp);
  } else if (kind == NOTIFY_INTERFACE && callback) {
    // A C++ object with one virtual method, NotifyCallback, and no IUnknown.
    void **vtbl = *(void ***)callback;
    ((notify_method)vtbl[0])(callback, wp, lp);
  }
}

static void position_variant(ULONGLONG pos, VARIANT *out) {
  VariantInit(out);
  if (pos <= 0x7fffffff) {
    V_VT(out) = VT_I4;
    V_I4(out) = (LONG)pos;
  } else {
    V_VT(out) = VT_R8;
    V_R8(out) = (double)pos;
  }
}

static void drain_automation(Voice *v) {
  for (;;) {
    IDispatch *sinks[MAX_SINKS];
    int n = 0;
    AutoEvent ev;
    EnterCriticalSection(&v->cs);
    if (v->auto_count == 0) {
      LeaveCriticalSection(&v->cs);
      return;
    }
    ev = v->auto_events[v->auto_first];
    v->auto_first = (v->auto_first + 1) % MAX_EVENTS;
    v->auto_count--;
    for (int i = 0; i < MAX_SINKS; ++i)
      if (v->sinks[i].sink) {
        sinks[n] = v->sinks[i].sink;
        IDispatch_AddRef(sinks[n]);
        ++n;
      }
    LeaveCriticalSection(&v->cs);
    VARIANT args[2];
    position_variant(ev.position, &args[0]);   // arguments go last first
    VariantInit(&args[1]);
    V_VT(&args[1]) = VT_I4;
    V_I4(&args[1]) = (LONG)ev.stream;
    DISPPARAMS dp = {args, NULL, 2, 0};
    for (int i = 0; i < n; ++i) {
      IDispatch_Invoke(sinks[i], ev.id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &dp, NULL, NULL, NULL);
      IDispatch_Release(sinks[i]);
    }
  }
}

static void raise_event(Voice *v, int id, ULONG stream, ULONGLONG offset) {
  ULONGLONG bit = 1ull << id;
  bool automation = false;
  EnterCriticalSection(&v->cs);
  if (v->queued_interest & bit) {
    if (v->event_count == MAX_EVENTS) {   // nobody is reading them: the oldest goes
      v->event_first = (v->event_first + 1) % MAX_EVENTS;
      v->event_count--;
    }
    SPEVENT *e = &v->events[(v->event_first + v->event_count++) % MAX_EVENTS];
    memset(e, 0, sizeof *e);
    e->eEventId = (WORD)id;
    e->elParamType = SPET_LPARAM_IS_UNDEFINED;
    e->ulStreamNum = stream;
    e->ullAudioStreamOffset = offset;
  }
  bool notify = (v->interest & bit) && v->notify != NOTIFY_NONE;
  bool any_sink = false;
  for (int i = 0; i < MAX_SINKS; ++i) any_sink |= v->sinks[i].sink != NULL;
  if (any_sink && (v->auto_interest & (LONG)bit) && v->auto_count < MAX_EVENTS) {
    AutoEvent *a = &v->auto_events[(v->auto_first + v->auto_count++) % MAX_EVENTS];
    a->id = id == SPEI_START_ ? 1 : 2;   // DISPID_SVEStreamStart, DISPID_SVEStreamEnd
    a->stream = stream;
    a->position = offset;
    automation = true;
  }
  HWND window = v->auto_window;
  bool direct = v->auto_direct;
  LeaveCriticalSection(&v->cs);
  if (notify) signal_notify(v);
  if (automation) {
    if (direct)
      drain_automation(v);
    else if (window)
      PostMessageW(window, WM_SOMMELIER_EVENTS, 0, 0);
  }
}

// ---- the voice's thread ----

typedef struct {
  Voice *v;
  LONG generation;
} RunContext;

static bool item_aborted(void *context) {
  RunContext *c = context;
  return c->v->generation != c->generation || c->v->quit;
}

static HRESULT stream_write(void *context, const void *data, ULONG bytes, ULONG *written) {
  return ISequentialStream_Write((ISequentialStream *)context, data, bytes, written);
}

// SpeakStream: text streams are said like text; audio is copied into an output stream of the same format. Audio
// to the default output is not played (no game is known to need it).
static HRESULT speak_source(Voice *v, Item *it, ISpStreamFormat *out, const WCHAR *voice, LONG rate, USHORT volume,
                            RunContext *rc, ULONGLONG *written) {
  ISpStreamFormat *fmt = NULL;
  GUID id = GUID_NULL, out_id = GUID_NULL;
  WAVEFORMATEX *wfx = NULL, *out_wfx = NULL;
  HRESULT hr = S_OK;
  if (SUCCEEDED(IStream_QueryInterface(it->source, &IID_ISpStreamFormat, (void **)&fmt))) {
    ISpStreamFormat_GetFormat(fmt, &id, &wfx);
    ISpStreamFormat_Release(fmt);
  }
  if (IsEqualGUID(&id, &SPDFID_Text_)) {
    BYTE *data = NULL;
    SIZE_T size = 0, room = 0;
    for (;;) {
      if (size + 4096 > room) {
        BYTE *more = mem_realloc(data, room = room ? room * 2 : 8192);
        if (!more) break;
        data = more;
      }
      ULONG got = 0;
      if (FAILED(IStream_Read(it->source, data + size, 4096, &got)) || got == 0) break;
      size += got;
    }
    WCHAR *text = NULL;
    if (data) {
      if (size >= 2 && data[0] == 0xff && data[1] == 0xfe)
        text = wstr_dup((WCHAR *)(data + 2), (int)(size - 2) / 2);
      else
        text = wstr_dup((WCHAR *)data, (int)size / 2);   // SAPI's text streams are UTF-16
    }
    mem_free(data);
    if (text) {
      WCHAR *say = speech_text(text, 0);
      if (say && out) {
        hr = ISpStreamFormat_GetFormat(out, &out_id, &out_wfx);
        if (SUCCEEDED(hr))
          hr = render_to(stream_write, out, out_wfx, say, voice, rate, volume, item_aborted, rc, written);
      } else if (say && say[0])
        say_and_wait(say, item_aborted, rc);
      mem_free(say);
      mem_free(text);
    }
  } else if (out && wfx && SUCCEEDED(ISpStreamFormat_GetFormat(out, &out_id, &out_wfx)) && out_wfx &&
             out_wfx->nSamplesPerSec == wfx->nSamplesPerSec && out_wfx->nChannels == wfx->nChannels &&
             out_wfx->wBitsPerSample == wfx->wBitsPerSample && out_wfx->wFormatTag == wfx->wFormatTag) {
    BYTE buf[8192];
    ULONG got = 0, put = 0;
    while (!item_aborted(rc) && SUCCEEDED(IStream_Read(it->source, buf, sizeof buf, &got)) && got > 0) {
      hr = ISpStreamFormat_Write(out, buf, got, &put);
      *written += put;
      if (FAILED(hr)) break;
    }
  } else {
    sapi_log("SpeakStream: audio to the default output, or in another format, is not played");
  }
  (void)v;
  CoTaskMemFree(wfx);
  CoTaskMemFree(out_wfx);
  return hr;
}

static void run_item(Voice *v, Item *it, LONG generation) {
  EnterCriticalSection(&v->cs);
  ISpStreamFormat *out = v->out_stream;
  if (out) ISpStreamFormat_AddRef(out);
  WCHAR *voice = wstr_dup(v->voice_name ? v->voice_name : L"", -1);
  LONG rate = v->rate;
  USHORT volume = v->volume;
  LeaveCriticalSection(&v->cs);

  RunContext rc = {v, generation};
  ULONGLONG written = 0;
  HRESULT hr = S_OK;
  raise_event(v, SPEI_START_, it->stream, 0);
  if (it->source) {
    hr = speak_source(v, it, out, voice, rate, volume, &rc, &written);
  } else if (out) {
    GUID id;
    WAVEFORMATEX *wfx = NULL;
    hr = ISpStreamFormat_GetFormat(out, &id, &wfx);
    if (SUCCEEDED(hr) && IsEqualGUID(&id, &SPDFID_WaveFormatEx_))
      hr = render_to(stream_write, out, wfx, it->text, voice, (int)rate, volume, item_aborted, &rc, &written);
    else if (SUCCEEDED(hr))
      sapi_log("speaking into a stream that is not audio: nothing written");
    CoTaskMemFree(wfx);
  } else if (it->text && it->text[0]) {
    say_and_wait(it->text, item_aborted, &rc);
  }
  EnterCriticalSection(&v->cs);
  v->last_hr = hr;
  LeaveCriticalSection(&v->cs);
  raise_event(v, SPEI_END_, it->stream, written);
  if (out) ISpStreamFormat_Release(out);
  mem_free(voice);
}

static void free_item(Item *it) {
  if (it->done) SetEvent(it->done);
  if (it->source) IStream_Release(it->source);
  mem_free(it->text);
  mem_free(it);
}

static void free_voice(Voice *v);

static DWORD WINAPI voice_thread(void *param) {
  Voice *v = param;
  CoInitializeEx(NULL, COINIT_MULTITHREADED);
  for (;;) {
    EnterCriticalSection(&v->cs);
    while (!v->quit && (!v->head || v->paused)) {
      if (!v->head) SetEvent(v->idle);
      LeaveCriticalSection(&v->cs);
      WaitForSingleObject(v->wake, INFINITE);
      EnterCriticalSection(&v->cs);
    }
    if (v->quit) {
      LeaveCriticalSection(&v->cs);
      break;
    }
    Item *it = NULL;
    LONG generation = v->generation;
    if (!v->paused && v->head) {
      it = v->head;
      v->head = it->next;
      if (!v->head) v->tail = NULL;
      v->busy = true;
      v->current_stream = it->stream;
    }
    LeaveCriticalSection(&v->cs);
    if (!it) continue;
    run_item(v, it, generation);
    EnterCriticalSection(&v->cs);
    v->busy = false;
    if (!v->head) SetEvent(v->idle);
    LeaveCriticalSection(&v->cs);
    free_item(it);
  }
  bool orphaned = v->orphaned;
  CoUninitialize();
  if (orphaned) free_voice(v);   // released from this thread (from inside a callback)
  FreeLibraryAndExitThread(g_module, 0);
  return 0;
}

// With v->cs held: drop everything queued, and stop the item under way. A line being said is stopped by the
// thread itself (say_and_wait sends the stop when it sees the generation change), before it takes anything
// queued after the purge. Nothing else is stopped: a stop clears the helper's whole queue, the screen reader's
// speech from other sources included, so a voice that is not speaking sends none.
static void purge_locked(Voice *v) {
  while (v->head) {
    Item *it = v->head;
    v->head = it->next;
    free_item(it);
  }
  v->tail = NULL;
  InterlockedIncrement(&v->generation);
  SetEvent(v->wake);
}

static void free_voice(Voice *v) {
  drop_window(v->callback_window);
  drop_window(v->auto_window);
  for (int i = 0; i < MAX_SINKS; ++i)
    if (v->sinks[i].sink) IDispatch_Release(v->sinks[i].sink);
  if (v->notify_sink) ISpNotifySink_Release(v->notify_sink);
  if (v->notify_event) CloseHandle(v->notify_event);
  if (v->voice) ISpObjectToken_Release(v->voice);
  if (v->out_stream) ISpStreamFormat_Release(v->out_stream);
  if (v->out_speech) ISpeechBaseStream_Release(v->out_speech);
  if (v->out_token) ISpObjectToken_Release(v->out_token);
  if (v->default_audio) ISpStreamFormat_Release(v->default_audio);
  if (v->ftm) IUnknown_Release(v->ftm);
  mem_free(v->voice_name);
  CloseHandle(v->wake);
  CloseHandle(v->idle);
  if (v->thread) CloseHandle(v->thread);
  DeleteCriticalSection(&v->cs);
  mem_free(v);
  module_unlock();
}

static ULONG voice_release(Voice *v) {
  LONG r = InterlockedDecrement(&v->ref);
  if (r) return r;
  // No window may hand the voice out again from here on.
  if (v->callback_window || v->auto_window) {
    EnterCriticalSection(&g_window_lock);
    if (v->callback_window) SetWindowLongPtrW(v->callback_window, GWLP_USERDATA, 0);
    if (v->auto_window) SetWindowLongPtrW(v->auto_window, GWLP_USERDATA, 0);
    LeaveCriticalSection(&g_window_lock);
  }
  EnterCriticalSection(&v->cs);
  purge_locked(v);
  v->quit = true;
  bool on_thread = GetCurrentThreadId() == v->thread_id;
  v->orphaned = on_thread;
  LeaveCriticalSection(&v->cs);
  SetEvent(v->wake);
  if (on_thread) return 0;   // the thread frees the voice when it gets back to its loop
  WaitForSingleObject(v->thread, INFINITE);
  free_voice(v);
  return 0;
}

// ---- voice state ----

// With v->cs held: the voice to speak with, the default one if none was set.
static void ensure_voice_locked(Voice *v) {
  if (v->voice) return;
  ISpObjectToken *token = NULL;
  if (SUCCEEDED(category_default(SPCAT_VOICES, true, &token)) && token) {
    v->voice = token;
    mem_free(v->voice_name);
    v->voice_name = voice_name_for(token);
  }
}

static HRESULT set_output(Voice *v, IUnknown *output, ISpeechBaseStream *speech) {
  ISpStreamFormat *stream = NULL;
  ISpObjectToken *token = NULL;
  ISpAudio *audio = NULL;
  if (output && is_default_output(output)) output = NULL;   // AudioOutputStream's stand-in for the device
  if (output) {
    if (SUCCEEDED(IUnknown_QueryInterface(output, &IID_ISpAudio, (void **)&audio))) {
      ISpAudio_Release(audio);   // an audio device: the default output
    } else if (FAILED(IUnknown_QueryInterface(output, &IID_ISpStreamFormat, (void **)&stream))) {
      token = token_unwrap(output);
      if (!token) return E_INVALIDARG;
    }
  }
  EnterCriticalSection(&v->cs);
  if (v->out_stream) ISpStreamFormat_Release(v->out_stream);
  if (v->out_speech) ISpeechBaseStream_Release(v->out_speech);
  if (v->out_token) ISpObjectToken_Release(v->out_token);
  v->out_stream = stream;
  v->out_speech = stream ? speech : NULL;
  if (v->out_speech) ISpeechBaseStream_AddRef(v->out_speech);
  v->out_token = token;
  LeaveCriticalSection(&v->cs);
  return S_OK;
}

static HRESULT speak(Voice *v, const WCHAR *text, IStream *source, DWORD flags, ULONG *stream_number) {
  if (stream_number) *stream_number = 0;
  if (!text && !source) {
    if (!(flags & SPF_PURGEBEFORESPEAK)) return E_POINTER;
    EnterCriticalSection(&v->cs);
    purge_locked(v);
    LeaveCriticalSection(&v->cs);
    return S_OK;
  }
  Item *it = mem_zalloc(sizeof *it);
  if (!it) return E_OUTOFMEMORY;
  if (text) {
    WCHAR *raw = (flags & SPF_IS_FILENAME) ? file_text(text) : NULL;
    if ((flags & SPF_IS_FILENAME) && !raw) {
      mem_free(it);
      return STG_E_FILENOTFOUND;
    }
    it->text = speech_text(raw ? raw : text, flags);
    mem_free(raw);
    if (!it->text) {
      mem_free(it);
      return E_OUTOFMEMORY;
    }
  } else {
    it->source = source;
    IStream_AddRef(source);
  }
  // A synchronous Speak waits for its line, except on the voice's own thread (from inside a callback), which would
  // wait for itself.
  bool wait = !(flags & SPF_ASYNC) && GetCurrentThreadId() != v->thread_id;
  HANDLE done = wait ? CreateEventW(NULL, TRUE, FALSE, NULL) : NULL;
  it->done = done;
  EnterCriticalSection(&v->cs);
  if (flags & SPF_PURGEBEFORESPEAK) purge_locked(v);
  ensure_voice_locked(v);
  it->stream = ++v->last_queued;
  if (stream_number) *stream_number = it->stream;
  if (v->tail)
    v->tail->next = it;
  else
    v->head = it;
  v->tail = it;
  ResetEvent(v->idle);
  SetEvent(v->wake);
  LeaveCriticalSection(&v->cs);
  if (done) {
    WaitForSingleObject(done, INFINITE);
    CloseHandle(done);
    EnterCriticalSection(&v->cs);
    HRESULT hr = v->last_hr;
    LeaveCriticalSection(&v->cs);
    return hr;
  }
  return S_OK;
}

static void get_status(Voice *v, SPVOICESTATUS *st) {
  memset(st, 0, sizeof *st);
  EnterCriticalSection(&v->cs);
  st->ulCurrentStream = v->current_stream;
  st->ulLastStreamQueued = v->last_queued;
  st->hrLastResult = v->last_hr;
  st->dwRunningState = v->busy || v->head ? SPRS_IS_SPEAKING : SPRS_DONE;
  LeaveCriticalSection(&v->cs);
}

static HRESULT skip(Voice *v, const WCHAR *type, LONG items, ULONG *skipped) {
  if (skipped) *skipped = 0;
  if (!type || !wstr_ieq(type, L"Sentence")) return E_INVALIDARG;
  if (items <= 0) return S_OK;   // back, or the same sentence again: not supported, nothing skipped
  EnterCriticalSection(&v->cs);
  // Sommelier says a whole Speak as one sentence: skipping one ends the line under way.
  if (v->busy) {
    InterlockedIncrement(&v->generation);
    if (skipped) *skipped = 1;
  }
  LeaveCriticalSection(&v->cs);
  return S_OK;
}

// ---- ISpVoice ----

static HRESULT WINAPI sv_QueryInterface(ISpVoice *iface, REFIID riid, void **out) {
  Voice *v = from_sp(iface);
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ISpNotifySource) ||
      IsEqualIID(riid, &IID_ISpEventSource) || IsEqualIID(riid, &IID_ISpVoice))
    *out = &v->ISpVoice_iface;
  else if (IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_ISpeechVoice))
    *out = &v->ISpeechVoice_iface;
  else if (IsEqualIID(riid, &IID_IConnectionPointContainer))
    *out = &v->IConnectionPointContainer_iface;
  else if (IsEqualIID(riid, &IID_IProvideClassInfo) || IsEqualIID(riid, &IID_IProvideClassInfo2))
    *out = &v->IProvideClassInfo2_iface;
  else if (IsEqualIID(riid, &IID_IMarshal) && v->ftm)
    return IUnknown_QueryInterface(v->ftm, riid, out);
  else {
    *out = NULL;
    return E_NOINTERFACE;
  }
  InterlockedIncrement(&v->ref);
  return S_OK;
}
static ULONG WINAPI sv_AddRef(ISpVoice *iface) { return InterlockedIncrement(&from_sp(iface)->ref); }
static ULONG WINAPI sv_Release(ISpVoice *iface) { return voice_release(from_sp(iface)); }

static void clear_notify_locked(Voice *v) {
  if (v->notify_sink) ISpNotifySink_Release(v->notify_sink);
  v->notify_sink = NULL;
  v->notify_callback = NULL;
  v->notify = NOTIFY_NONE;
}

static HRESULT WINAPI sv_SetNotifySink(ISpVoice *iface, ISpNotifySink *sink) {
  Voice *v = from_sp(iface);
  EnterCriticalSection(&v->cs);
  clear_notify_locked(v);
  if (sink) {
    v->notify_sink = sink;
    ISpNotifySink_AddRef(sink);
    v->notify = NOTIFY_SINK;
  }
  LeaveCriticalSection(&v->cs);
  return S_OK;
}
static HRESULT WINAPI sv_SetNotifyWindowMessage(ISpVoice *iface, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  Voice *v = from_sp(iface);
  if (!IsWindow(hwnd)) return E_INVALIDARG;
  EnterCriticalSection(&v->cs);
  clear_notify_locked(v);
  v->notify_hwnd = hwnd;
  v->notify_msg = msg;
  v->notify_wp = wp;
  v->notify_lp = lp;
  v->notify = NOTIFY_WINDOW;
  LeaveCriticalSection(&v->cs);
  return S_OK;
}
static HRESULT set_callback(Voice *v, NotifyKind kind, void *callback, WPARAM wp, LPARAM lp) {
  if (!callback) return E_INVALIDARG;
  HWND old = NULL, made = NULL;
  EnterCriticalSection(&v->cs);
  bool need = !v->callback_window || GetWindowThreadProcessId(v->callback_window, NULL) != GetCurrentThreadId();
  LeaveCriticalSection(&v->cs);
  if (need && !(made = make_window(v))) return E_FAIL;
  EnterCriticalSection(&v->cs);
  if (made) {
    old = v->callback_window;
    v->callback_window = made;
  }
  clear_notify_locked(v);
  v->notify_callback = callback;
  v->notify_wp = wp;
  v->notify_lp = lp;
  v->notify = kind;
  LeaveCriticalSection(&v->cs);
  drop_window(old);
  return S_OK;
}
static HRESULT WINAPI sv_SetNotifyCallbackFunction(ISpVoice *iface, SPNOTIFYCALLBACK *fn, WPARAM wp, LPARAM lp) {
  return set_callback(from_sp(iface), NOTIFY_CALLBACK, (void *)fn, wp, lp);
}
static HRESULT WINAPI sv_SetNotifyCallbackInterface(ISpVoice *iface, ISpNotifyCallback *cb, WPARAM wp, LPARAM lp) {
  return set_callback(from_sp(iface), NOTIFY_INTERFACE, (void *)cb, wp, lp);
}
static HRESULT WINAPI sv_SetNotifyWin32Event(ISpVoice *iface) {
  Voice *v = from_sp(iface);
  EnterCriticalSection(&v->cs);
  clear_notify_locked(v);
  if (!v->notify_event) v->notify_event = CreateEventW(NULL, FALSE, FALSE, NULL);
  v->notify = v->notify_event ? NOTIFY_EVENT : NOTIFY_NONE;
  LeaveCriticalSection(&v->cs);
  return v->notify_event ? S_OK : E_FAIL;
}
static HRESULT WINAPI sv_WaitForNotifyEvent(ISpVoice *iface, DWORD ms) {
  Voice *v = from_sp(iface);
  EnterCriticalSection(&v->cs);
  HANDLE event = v->notify == NOTIFY_EVENT ? v->notify_event : NULL;
  LeaveCriticalSection(&v->cs);
  if (!event) return SPERR_UNINITIALIZED;
  return WaitForSingleObject(event, ms) == WAIT_OBJECT_0 ? S_OK : S_FALSE;
}
static HANDLE WINAPI sv_GetNotifyEventHandle(ISpVoice *iface) {
  Voice *v = from_sp(iface);
  EnterCriticalSection(&v->cs);
  HANDLE event = v->notify == NOTIFY_EVENT ? v->notify_event : NULL;
  LeaveCriticalSection(&v->cs);
  return event;
}
static HRESULT WINAPI sv_SetInterest(ISpVoice *iface, ULONGLONG interest, ULONGLONG queued) {
  Voice *v = from_sp(iface);
  EnterCriticalSection(&v->cs);
  v->interest = interest;
  v->queued_interest = queued;
  LeaveCriticalSection(&v->cs);
  return S_OK;
}
static HRESULT WINAPI sv_GetEvents(ISpVoice *iface, ULONG count, SPEVENT *events, ULONG *fetched) {
  Voice *v = from_sp(iface);
  ULONG n = 0;
  if (!events) return E_POINTER;
  EnterCriticalSection(&v->cs);
  while (n < count && v->event_count > 0) {
    events[n++] = v->events[v->event_first];
    v->event_first = (v->event_first + 1) % MAX_EVENTS;
    v->event_count--;
  }
  LeaveCriticalSection(&v->cs);
  if (fetched) *fetched = n;
  return n == count ? S_OK : S_FALSE;
}
static HRESULT WINAPI sv_GetInfo(ISpVoice *iface, SPEVENTSOURCEINFO *info) {
  Voice *v = from_sp(iface);
  if (!info) return E_POINTER;
  EnterCriticalSection(&v->cs);
  info->ullEventInterest = v->interest;
  info->ullQueuedInterest = v->queued_interest;
  info->ulCount = v->event_count;
  LeaveCriticalSection(&v->cs);
  return S_OK;
}
static HRESULT WINAPI sv_SetOutput(ISpVoice *iface, IUnknown *output, BOOL allow_changes) {
  Voice *v = from_sp(iface);
  v->allow_format_changes = allow_changes;
  return set_output(v, output, NULL);
}
static HRESULT WINAPI sv_GetOutputObjectToken(ISpVoice *iface, ISpObjectToken **token) {
  Voice *v = from_sp(iface);
  if (!token) return E_POINTER;
  EnterCriticalSection(&v->cs);
  *token = v->out_token;
  if (*token) ISpObjectToken_AddRef(*token);
  bool stream = v->out_stream != NULL;
  LeaveCriticalSection(&v->cs);
  if (!*token && !stream) category_default(SPCAT_AUDIOOUT, false, token);
  return *token ? S_OK : S_FALSE;
}
// For the default output, SAPI hands back its audio device, whose format callers read (Prism 0.18's SAPI backend
// will not start without one). Wine's SpMMAudioOut stands in; it is never written to.
static HRESULT WINAPI sv_GetOutputStream(ISpVoice *iface, ISpStreamFormat **stream) {
  Voice *v = from_sp(iface);
  if (!stream) return E_POINTER;
  EnterCriticalSection(&v->cs);
  *stream = v->out_stream;
  bool need_audio = !*stream && !v->default_audio;
  LeaveCriticalSection(&v->cs);
  ISpStreamFormat *audio = NULL;
  if (need_audio)
    CoCreateInstance(&CLSID_SpMMAudioOut, NULL, CLSCTX_INPROC_SERVER, &IID_ISpStreamFormat, (void **)&audio);
  EnterCriticalSection(&v->cs);
  if (audio && !v->default_audio) {
    v->default_audio = audio;
    audio = NULL;
  }
  *stream = v->out_stream ? v->out_stream : v->default_audio;
  if (*stream) ISpStreamFormat_AddRef(*stream);
  LeaveCriticalSection(&v->cs);
  if (audio) ISpStreamFormat_Release(audio);
  return *stream ? S_OK : SPERR_NOT_FOUND;
}
static HRESULT WINAPI sv_Pause(ISpVoice *iface) {
  Voice *v = from_sp(iface);
  EnterCriticalSection(&v->cs);
  v->paused = true;   // the line under way finishes; the next waits for Resume
  LeaveCriticalSection(&v->cs);
  return S_OK;
}
static HRESULT WINAPI sv_Resume(ISpVoice *iface) {
  Voice *v = from_sp(iface);
  EnterCriticalSection(&v->cs);
  v->paused = false;
  SetEvent(v->wake);
  LeaveCriticalSection(&v->cs);
  return S_OK;
}
static HRESULT WINAPI sv_SetVoice(ISpVoice *iface, ISpObjectToken *token) {
  Voice *v = from_sp(iface);
  WCHAR *name = token ? voice_name_for(token) : NULL;
  EnterCriticalSection(&v->cs);
  if (v->voice) ISpObjectToken_Release(v->voice);
  v->voice = token;
  if (token) ISpObjectToken_AddRef(token);
  mem_free(v->voice_name);
  v->voice_name = name;
  ensure_voice_locked(v);
  LeaveCriticalSection(&v->cs);
  return S_OK;
}
static HRESULT WINAPI sv_GetVoice(ISpVoice *iface, ISpObjectToken **token) {
  Voice *v = from_sp(iface);
  if (!token) return E_POINTER;
  EnterCriticalSection(&v->cs);
  ensure_voice_locked(v);
  *token = v->voice;
  if (*token) ISpObjectToken_AddRef(*token);
  LeaveCriticalSection(&v->cs);
  return *token ? S_OK : SPERR_NOT_FOUND;
}
static HRESULT WINAPI sv_Speak(ISpVoice *iface, LPCWSTR text, DWORD flags, ULONG *stream_number) {
  return speak(from_sp(iface), text, NULL, flags, stream_number);
}
static HRESULT WINAPI sv_SpeakStream(ISpVoice *iface, IStream *stream, DWORD flags, ULONG *stream_number) {
  if (!stream) return E_POINTER;
  return speak(from_sp(iface), NULL, stream, flags, stream_number);
}
static HRESULT WINAPI sv_GetStatus(ISpVoice *iface, SPVOICESTATUS *status, LPWSTR *bookmark) {
  if (status) get_status(from_sp(iface), status);
  if (bookmark) {
    *bookmark = CoTaskMemAlloc(sizeof(WCHAR));
    if (*bookmark) **bookmark = 0;
  }
  return S_OK;
}
static HRESULT WINAPI sv_Skip(ISpVoice *iface, LPCWSTR type, LONG items, ULONG *skipped) {
  return skip(from_sp(iface), type, items, skipped);
}
static HRESULT WINAPI sv_SetPriority(ISpVoice *iface, SPVPRIORITY p) {
  from_sp(iface)->priority = p;
  return S_OK;
}
static HRESULT WINAPI sv_GetPriority(ISpVoice *iface, SPVPRIORITY *p) {
  if (!p) return E_POINTER;
  *p = from_sp(iface)->priority;
  return S_OK;
}
static HRESULT WINAPI sv_SetAlertBoundary(ISpVoice *iface, SPEVENTENUM b) {
  from_sp(iface)->alert = b;
  return S_OK;
}
static HRESULT WINAPI sv_GetAlertBoundary(ISpVoice *iface, SPEVENTENUM *b) {
  if (!b) return E_POINTER;
  *b = from_sp(iface)->alert;
  return S_OK;
}
static HRESULT WINAPI sv_SetRate(ISpVoice *iface, LONG rate) {
  from_sp(iface)->rate = rate < -10 ? -10 : rate > 10 ? 10 : rate;
  return S_OK;
}
static HRESULT WINAPI sv_GetRate(ISpVoice *iface, LONG *rate) {
  if (!rate) return E_POINTER;
  *rate = from_sp(iface)->rate;
  return S_OK;
}
static HRESULT WINAPI sv_SetVolume(ISpVoice *iface, USHORT volume) {
  if (volume > 100) return E_INVALIDARG;
  from_sp(iface)->volume = volume;
  return S_OK;
}
static HRESULT WINAPI sv_GetVolume(ISpVoice *iface, USHORT *volume) {
  if (!volume) return E_POINTER;
  *volume = from_sp(iface)->volume;
  return S_OK;
}
static HRESULT WINAPI sv_WaitUntilDone(ISpVoice *iface, ULONG ms) {
  return WaitForSingleObject(from_sp(iface)->idle, ms) == WAIT_OBJECT_0 ? S_OK : S_FALSE;
}
static HRESULT WINAPI sv_SetSyncSpeakTimeout(ISpVoice *iface, ULONG ms) {
  from_sp(iface)->sync_timeout = ms;
  return S_OK;
}
static HRESULT WINAPI sv_GetSyncSpeakTimeout(ISpVoice *iface, ULONG *ms) {
  if (!ms) return E_POINTER;
  *ms = from_sp(iface)->sync_timeout;
  return S_OK;
}
static HANDLE WINAPI sv_SpeakCompleteEvent(ISpVoice *iface) { return from_sp(iface)->idle; }
static HRESULT WINAPI sv_IsUISupported(ISpVoice *iface, LPCWSTR type, void *extra, ULONG extra_size, BOOL *supported) {
  (void)iface;
  (void)type;
  (void)extra;
  (void)extra_size;
  if (!supported) return E_POINTER;
  *supported = FALSE;
  return S_OK;
}
static HRESULT WINAPI sv_DisplayUI(ISpVoice *iface, HWND parent, LPCWSTR title, LPCWSTR type, void *extra,
                                   ULONG extra_size) {
  (void)iface;
  (void)parent;
  (void)title;
  (void)type;
  (void)extra;
  (void)extra_size;
  return S_OK;
}

static const ISpVoiceVtbl sv_vtbl = {
    sv_QueryInterface, sv_AddRef, sv_Release, sv_SetNotifySink, sv_SetNotifyWindowMessage,
    sv_SetNotifyCallbackFunction, sv_SetNotifyCallbackInterface, sv_SetNotifyWin32Event, sv_WaitForNotifyEvent,
    sv_GetNotifyEventHandle, sv_SetInterest, sv_GetEvents, sv_GetInfo, sv_SetOutput, sv_GetOutputObjectToken,
    sv_GetOutputStream, sv_Pause, sv_Resume, sv_SetVoice, sv_GetVoice, sv_Speak, sv_SpeakStream, sv_GetStatus,
    sv_Skip, sv_SetPriority, sv_GetPriority, sv_SetAlertBoundary, sv_GetAlertBoundary, sv_SetRate, sv_GetRate,
    sv_SetVolume, sv_GetVolume, sv_WaitUntilDone, sv_SetSyncSpeakTimeout, sv_GetSyncSpeakTimeout,
    sv_SpeakCompleteEvent, sv_IsUISupported, sv_DisplayUI,
};

// ---- ISpeechVoice ----

static HRESULT WINAPI av_QueryInterface(ISpeechVoice *iface, REFIID riid, void **out) {
  return sv_QueryInterface(&from_auto(iface)->ISpVoice_iface, riid, out);
}
static ULONG WINAPI av_AddRef(ISpeechVoice *iface) { return InterlockedIncrement(&from_auto(iface)->ref); }
static ULONG WINAPI av_Release(ISpeechVoice *iface) { return voice_release(from_auto(iface)); }
static HRESULT WINAPI av_GetTypeInfoCount(ISpeechVoice *iface, UINT *n) {
  (void)iface;
  *n = 1;
  return S_OK;
}
static HRESULT WINAPI av_GetTypeInfo(ISpeechVoice *iface, UINT i, LCID lcid, ITypeInfo **ti) {
  (void)iface;
  (void)lcid;
  return disp_GetTypeInfo(&IID_ISpeechVoice, i, ti);
}
static HRESULT WINAPI av_GetIDsOfNames(ISpeechVoice *iface, REFIID riid, LPOLESTR *names, UINT n, LCID lcid,
                                       DISPID *ids) {
  (void)iface;
  (void)riid;
  (void)lcid;
  return disp_GetIDsOfNames(&IID_ISpeechVoice, names, n, ids);
}
static HRESULT WINAPI av_Invoke(ISpeechVoice *iface, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *p,
                                VARIANT *r, EXCEPINFO *e, UINT *a) {
  (void)riid;
  (void)lcid;
  return disp_Invoke(&IID_ISpeechVoice, iface, id, flags, p, r, e, a);
}
static HRESULT WINAPI av_get_Status(ISpeechVoice *iface, ISpeechVoiceStatus **status) {
  SPVOICESTATUS st;
  get_status(from_auto(iface), &st);
  return voice_status_create(&st, NULL, status);
}
static HRESULT WINAPI av_get_Voice(ISpeechVoice *iface, ISpeechObjectToken **voice) {
  Voice *v = from_auto(iface);
  EnterCriticalSection(&v->cs);
  ensure_voice_locked(v);
  ISpObjectToken *token = v->voice;
  if (token) ISpObjectToken_AddRef(token);
  LeaveCriticalSection(&v->cs);
  HRESULT hr = token_wrap(token, voice);
  if (token) ISpObjectToken_Release(token);
  return hr;
}
static HRESULT WINAPI av_putref_Voice(ISpeechVoice *iface, ISpeechObjectToken *voice) {
  ISpObjectToken *token = token_unwrap((IUnknown *)voice);
  if (voice && !token) return E_INVALIDARG;
  HRESULT hr = sv_SetVoice(&from_auto(iface)->ISpVoice_iface, token);
  if (token) ISpObjectToken_Release(token);
  return hr;
}
static HRESULT WINAPI av_get_AudioOutput(ISpeechVoice *iface, ISpeechObjectToken **output) {
  ISpObjectToken *token = NULL;
  sv_GetOutputObjectToken(&from_auto(iface)->ISpVoice_iface, &token);
  HRESULT hr = token_wrap(token, output);
  if (token) ISpObjectToken_Release(token);
  return hr;
}
static HRESULT WINAPI av_putref_AudioOutput(ISpeechVoice *iface, ISpeechObjectToken *output) {
  return set_output(from_auto(iface), (IUnknown *)output, NULL);
}
// A stream given through automation comes back as it was given; one given to ISpVoice::SetOutput comes back as its
// automation side, if it has one. For the default output, SAPI's audio device: its format is what callers read.
static HRESULT WINAPI av_get_AudioOutputStream(ISpeechVoice *iface, ISpeechBaseStream **stream) {
  Voice *v = from_auto(iface);
  if (!stream) return E_POINTER;
  EnterCriticalSection(&v->cs);
  *stream = v->out_speech;
  if (*stream) ISpeechBaseStream_AddRef(*stream);
  ISpStreamFormat *out = v->out_stream;
  if (!*stream && out) ISpStreamFormat_QueryInterface(out, &IID_ISpeechBaseStream, (void **)stream);
  LeaveCriticalSection(&v->cs);
  if (*stream || out) return S_OK;
  ISpStreamFormat *audio = NULL;
  GUID id;
  WAVEFORMATEX *wfx = NULL;
  if (SUCCEEDED(sv_GetOutputStream(&v->ISpVoice_iface, &audio)) && audio) {
    if (FAILED(ISpStreamFormat_GetFormat(audio, &id, &wfx)) || !IsEqualGUID(&id, &SPDFID_WaveFormatEx_)) {
      CoTaskMemFree(wfx);
      wfx = NULL;
    }
    ISpStreamFormat_Release(audio);
  }
  HRESULT hr = default_output_create(wfx, stream);
  CoTaskMemFree(wfx);
  return hr;
}
static HRESULT WINAPI av_putref_AudioOutputStream(ISpeechVoice *iface, ISpeechBaseStream *stream) {
  return set_output(from_auto(iface), (IUnknown *)stream, stream);
}
static HRESULT WINAPI av_get_Rate(ISpeechVoice *iface, LONG *rate) {
  return sv_GetRate(&from_auto(iface)->ISpVoice_iface, rate);
}
static HRESULT WINAPI av_put_Rate(ISpeechVoice *iface, LONG rate) {
  return sv_SetRate(&from_auto(iface)->ISpVoice_iface, rate);
}
static HRESULT WINAPI av_get_Volume(ISpeechVoice *iface, LONG *volume) {
  if (!volume) return E_POINTER;
  *volume = from_auto(iface)->volume;
  return S_OK;
}
static HRESULT WINAPI av_put_Volume(ISpeechVoice *iface, LONG volume) {
  if (volume < 0 || volume > 100) return E_INVALIDARG;
  from_auto(iface)->volume = (USHORT)volume;
  return S_OK;
}
static HRESULT WINAPI av_put_AllowAudioOutputFormatChangesOnNextSet(ISpeechVoice *iface, VARIANT_BOOL allow) {
  from_auto(iface)->allow_format_changes = allow != VARIANT_FALSE;
  return S_OK;
}
static HRESULT WINAPI av_get_AllowAudioOutputFormatChangesOnNextSet(ISpeechVoice *iface, VARIANT_BOOL *allow) {
  if (!allow) return E_POINTER;
  *allow = from_auto(iface)->allow_format_changes ? VARIANT_TRUE : VARIANT_FALSE;
  return S_OK;
}
static HRESULT WINAPI av_get_EventInterests(ISpeechVoice *iface, SpeechVoiceEvents *flags) {
  if (!flags) return E_POINTER;
  *flags = (SpeechVoiceEvents)from_auto(iface)->auto_interest;
  return S_OK;
}
static HRESULT WINAPI av_put_EventInterests(ISpeechVoice *iface, SpeechVoiceEvents flags) {
  Voice *v = from_auto(iface);
  EnterCriticalSection(&v->cs);
  v->auto_interest = (LONG)flags;
  LeaveCriticalSection(&v->cs);
  return S_OK;
}
static HRESULT WINAPI av_put_Priority(ISpeechVoice *iface, SpeechVoicePriority p) {
  return sv_SetPriority(&from_auto(iface)->ISpVoice_iface, (SPVPRIORITY)p);
}
static HRESULT WINAPI av_get_Priority(ISpeechVoice *iface, SpeechVoicePriority *p) {
  return sv_GetPriority(&from_auto(iface)->ISpVoice_iface, (SPVPRIORITY *)p);
}
static HRESULT WINAPI av_put_AlertBoundary(ISpeechVoice *iface, SpeechVoiceEvents b) {
  from_auto(iface)->alert = (SPEVENTENUM)b;
  return S_OK;
}
static HRESULT WINAPI av_get_AlertBoundary(ISpeechVoice *iface, SpeechVoiceEvents *b) {
  if (!b) return E_POINTER;
  *b = (SpeechVoiceEvents)from_auto(iface)->alert;
  return S_OK;
}
static HRESULT WINAPI av_put_SynchronousSpeakTimeout(ISpeechVoice *iface, LONG ms) {
  from_auto(iface)->sync_timeout = (ULONG)ms;
  return S_OK;
}
static HRESULT WINAPI av_get_SynchronousSpeakTimeout(ISpeechVoice *iface, LONG *ms) {
  if (!ms) return E_POINTER;
  *ms = (LONG)from_auto(iface)->sync_timeout;
  return S_OK;
}
static HRESULT WINAPI av_Speak(ISpeechVoice *iface, BSTR text, SpeechVoiceSpeakFlags flags, LONG *stream_number) {
  ULONG n = 0;
  // Automation passes "" for nothing (a purge): SAPI treats it like NULL.
  HRESULT hr = speak(from_auto(iface), (text && text[0]) || !(flags & SVSFPurgeBeforeSpeak) ? (text ? text : L"") : NULL,
                     NULL, (DWORD)flags, &n);
  if (stream_number) *stream_number = (LONG)n;
  return hr;
}
static HRESULT WINAPI av_SpeakStream(ISpeechVoice *iface, ISpeechBaseStream *stream, SpeechVoiceSpeakFlags flags,
                                     LONG *stream_number) {
  IStream *s = NULL;
  ULONG n = 0;
  if (!stream || FAILED(ISpeechBaseStream_QueryInterface(stream, &IID_IStream, (void **)&s))) return E_INVALIDARG;
  HRESULT hr = speak(from_auto(iface), NULL, s, (DWORD)flags, &n);
  IStream_Release(s);
  if (stream_number) *stream_number = (LONG)n;
  return hr;
}
static HRESULT WINAPI av_Pause(ISpeechVoice *iface) { return sv_Pause(&from_auto(iface)->ISpVoice_iface); }
static HRESULT WINAPI av_Resume(ISpeechVoice *iface) { return sv_Resume(&from_auto(iface)->ISpVoice_iface); }
static HRESULT WINAPI av_Skip(ISpeechVoice *iface, const BSTR type, LONG items, LONG *skipped) {
  ULONG n = 0;
  HRESULT hr = skip(from_auto(iface), type, items, &n);
  if (skipped) *skipped = (LONG)n;
  return hr;
}
static HRESULT WINAPI av_GetVoices(ISpeechVoice *iface, BSTR required, BSTR optional, ISpeechObjectTokens **tokens) {
  (void)iface;
  return category_tokens(SPCAT_VOICES, required, optional, true, tokens);
}
static HRESULT WINAPI av_GetAudioOutputs(ISpeechVoice *iface, BSTR required, BSTR optional,
                                         ISpeechObjectTokens **tokens) {
  (void)iface;
  return category_tokens(SPCAT_AUDIOOUT, required, optional, false, tokens);
}
static HRESULT WINAPI av_WaitUntilDone(ISpeechVoice *iface, LONG ms, VARIANT_BOOL *done) {
  HRESULT hr = sv_WaitUntilDone(&from_auto(iface)->ISpVoice_iface, ms < 0 ? INFINITE : (ULONG)ms);
  if (done) *done = hr == S_OK ? VARIANT_TRUE : VARIANT_FALSE;
  return S_OK;
}
static HRESULT WINAPI av_SpeakCompleteEvent(ISpeechVoice *iface, LONG *handle) {
  if (!handle) return E_POINTER;
  *handle = (LONG)(LONG_PTR)from_auto(iface)->idle;
  return S_OK;
}
static HRESULT WINAPI av_IsUISupported(ISpeechVoice *iface, const BSTR type, const VARIANT *extra,
                                       VARIANT_BOOL *supported) {
  (void)iface;
  (void)type;
  (void)extra;
  if (!supported) return E_POINTER;
  *supported = VARIANT_FALSE;
  return S_OK;
}
static HRESULT WINAPI av_DisplayUI(ISpeechVoice *iface, LONG hwnd, BSTR title, const BSTR type, const VARIANT *extra) {
  (void)iface;
  (void)hwnd;
  (void)title;
  (void)type;
  (void)extra;
  return S_OK;
}

static const ISpeechVoiceVtbl av_vtbl = {
    av_QueryInterface, av_AddRef, av_Release, av_GetTypeInfoCount, av_GetTypeInfo, av_GetIDsOfNames, av_Invoke,
    av_get_Status, av_get_Voice, av_putref_Voice, av_get_AudioOutput, av_putref_AudioOutput,
    av_get_AudioOutputStream, av_putref_AudioOutputStream, av_get_Rate, av_put_Rate, av_get_Volume, av_put_Volume,
    av_put_AllowAudioOutputFormatChangesOnNextSet, av_get_AllowAudioOutputFormatChangesOnNextSet,
    av_get_EventInterests, av_put_EventInterests, av_put_Priority, av_get_Priority, av_put_AlertBoundary,
    av_get_AlertBoundary, av_put_SynchronousSpeakTimeout, av_get_SynchronousSpeakTimeout, av_Speak, av_SpeakStream,
    av_Pause, av_Resume, av_Skip, av_GetVoices, av_GetAudioOutputs, av_WaitUntilDone, av_SpeakCompleteEvent,
    av_IsUISupported, av_DisplayUI,
};

// ---- connection point for _ISpeechVoiceEvents ----

static HRESULT WINAPI cpc_QueryInterface(IConnectionPointContainer *iface, REFIID riid, void **out) {
  return sv_QueryInterface(&from_cpc(iface)->ISpVoice_iface, riid, out);
}
static ULONG WINAPI cpc_AddRef(IConnectionPointContainer *iface) { return InterlockedIncrement(&from_cpc(iface)->ref); }
static ULONG WINAPI cpc_Release(IConnectionPointContainer *iface) { return voice_release(from_cpc(iface)); }
static HRESULT WINAPI cpc_EnumConnectionPoints(IConnectionPointContainer *iface, IEnumConnectionPoints **out) {
  (void)iface;
  *out = NULL;
  return E_NOTIMPL;
}
static HRESULT WINAPI cpc_FindConnectionPoint(IConnectionPointContainer *iface, REFIID riid, IConnectionPoint **out) {
  Voice *v = from_cpc(iface);
  if (!out) return E_POINTER;
  if (!IsEqualIID(riid, &DIID_ISpeechVoiceEvents_)) {
    *out = NULL;
    return CONNECT_E_NOCONNECTION;
  }
  *out = &v->IConnectionPoint_iface;
  InterlockedIncrement(&v->ref);
  return S_OK;
}
static const IConnectionPointContainerVtbl cpc_vtbl = {cpc_QueryInterface, cpc_AddRef, cpc_Release,
                                                       cpc_EnumConnectionPoints, cpc_FindConnectionPoint};

static HRESULT WINAPI cp_QueryInterface(IConnectionPoint *iface, REFIID riid, void **out) {
  Voice *v = from_cp(iface);
  if (!out) return E_POINTER;
  if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IConnectionPoint)) {
    *out = iface;
    InterlockedIncrement(&v->ref);
    return S_OK;
  }
  *out = NULL;
  return E_NOINTERFACE;
}
static ULONG WINAPI cp_AddRef(IConnectionPoint *iface) { return InterlockedIncrement(&from_cp(iface)->ref); }
static ULONG WINAPI cp_Release(IConnectionPoint *iface) { return voice_release(from_cp(iface)); }
static HRESULT WINAPI cp_GetConnectionInterface(IConnectionPoint *iface, IID *iid) {
  (void)iface;
  if (!iid) return E_POINTER;
  *iid = DIID_ISpeechVoiceEvents_;
  return S_OK;
}
static HRESULT WINAPI cp_GetConnectionPointContainer(IConnectionPoint *iface, IConnectionPointContainer **out) {
  Voice *v = from_cp(iface);
  if (!out) return E_POINTER;
  *out = &v->IConnectionPointContainer_iface;
  InterlockedIncrement(&v->ref);
  return S_OK;
}
static HRESULT WINAPI cp_Advise(IConnectionPoint *iface, IUnknown *sink, DWORD *cookie) {
  Voice *v = from_cp(iface);
  IDispatch *disp = NULL;
  if (!sink || !cookie) return E_POINTER;
  *cookie = 0;
  if (FAILED(IUnknown_QueryInterface(sink, &DIID_ISpeechVoiceEvents_, (void **)&disp)) &&
      FAILED(IUnknown_QueryInterface(sink, &IID_IDispatch, (void **)&disp)))
    return CONNECT_E_CANNOTCONNECT;
  APTTYPE type = APTTYPE_STA;
  APTTYPEQUALIFIER qualifier;
  bool mta = SUCCEEDED(CoGetApartmentType(&type, &qualifier)) && type == APTTYPE_MTA;
  HWND made = NULL;
  EnterCriticalSection(&v->cs);
  bool need_window = !mta && !v->auto_window;
  LeaveCriticalSection(&v->cs);
  if (need_window) made = make_window(v);
  EnterCriticalSection(&v->cs);
  int slot = -1;
  for (int i = 0; i < MAX_SINKS && slot < 0; ++i)
    if (!v->sinks[i].sink) slot = i;
  if (slot >= 0) {
    v->sinks[slot].sink = disp;
    v->sinks[slot].cookie = *cookie = ++v->next_cookie;
    if (mta) v->auto_direct = true;
    if (made && !v->auto_window) {
      v->auto_window = made;
      made = NULL;
    }
  }
  LeaveCriticalSection(&v->cs);
  drop_window(made);
  if (slot < 0) {
    IDispatch_Release(disp);
    return CONNECT_E_ADVISELIMIT;
  }
  return S_OK;
}
static HRESULT WINAPI cp_Unadvise(IConnectionPoint *iface, DWORD cookie) {
  Voice *v = from_cp(iface);
  IDispatch *gone = NULL;
  EnterCriticalSection(&v->cs);
  for (int i = 0; i < MAX_SINKS; ++i)
    if (v->sinks[i].sink && v->sinks[i].cookie == cookie) {
      gone = v->sinks[i].sink;
      v->sinks[i].sink = NULL;
    }
  LeaveCriticalSection(&v->cs);
  if (!gone) return CONNECT_E_NOCONNECTION;
  IDispatch_Release(gone);
  return S_OK;
}
static HRESULT WINAPI cp_EnumConnections(IConnectionPoint *iface, IEnumConnections **out) {
  (void)iface;
  *out = NULL;
  return E_NOTIMPL;
}
static const IConnectionPointVtbl cp_vtbl = {cp_QueryInterface, cp_AddRef, cp_Release, cp_GetConnectionInterface,
                                             cp_GetConnectionPointContainer, cp_Advise, cp_Unadvise,
                                             cp_EnumConnections};

// ---- IProvideClassInfo2, for VBScript's WScript.CreateObject with an event prefix, and pywin32 ----

static HRESULT WINAPI pci_QueryInterface(IProvideClassInfo2 *iface, REFIID riid, void **out) {
  return sv_QueryInterface(&from_pci(iface)->ISpVoice_iface, riid, out);
}
static ULONG WINAPI pci_AddRef(IProvideClassInfo2 *iface) { return InterlockedIncrement(&from_pci(iface)->ref); }
static ULONG WINAPI pci_Release(IProvideClassInfo2 *iface) { return voice_release(from_pci(iface)); }
static HRESULT WINAPI pci_GetClassInfo(IProvideClassInfo2 *iface, ITypeInfo **ti) {
  (void)iface;
  if (!ti) return E_POINTER;
  return typeinfo_get(&CLSID_SpVoice, ti);
}
static HRESULT WINAPI pci_GetGUID(IProvideClassInfo2 *iface, DWORD kind, GUID *guid) {
  (void)iface;
  if (!guid) return E_POINTER;
  if (kind != GUIDKIND_DEFAULT_SOURCE_DISP_IID) return E_INVALIDARG;
  *guid = DIID_ISpeechVoiceEvents_;
  return S_OK;
}
static const IProvideClassInfo2Vtbl pci_vtbl = {pci_QueryInterface, pci_AddRef, pci_Release, pci_GetClassInfo,
                                                pci_GetGUID};

HRESULT voice_create(REFIID riid, void **out) {
  Voice *v = mem_zalloc(sizeof *v);
  if (!v) return E_OUTOFMEMORY;
  v->ISpVoice_iface.lpVtbl = (ISpVoiceVtbl *)&sv_vtbl;
  v->ISpeechVoice_iface.lpVtbl = (ISpeechVoiceVtbl *)&av_vtbl;
  v->IConnectionPointContainer_iface.lpVtbl = (IConnectionPointContainerVtbl *)&cpc_vtbl;
  v->IConnectionPoint_iface.lpVtbl = (IConnectionPointVtbl *)&cp_vtbl;
  v->IProvideClassInfo2_iface.lpVtbl = (IProvideClassInfo2Vtbl *)&pci_vtbl;
  v->ref = 1;
  v->volume = 100;
  v->priority = SPVPRI_NORMAL;
  v->alert = SPEI_WORD_BOUNDARY;
  v->sync_timeout = 10000;
  v->interest = v->queued_interest = DEFAULT_INTEREST;
  v->auto_interest = DEFAULT_AUTOMATION_INTEREST;
  InitializeCriticalSection(&v->cs);
  v->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
  v->idle = CreateEventW(NULL, TRUE, TRUE, NULL);
  HMODULE self = NULL;
  // The thread keeps the DLL loaded until it has left it (FreeLibraryAndExitThread).
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void *)voice_thread, &self);
  v->thread = v->wake && v->idle && self ? CreateThread(NULL, 0, voice_thread, v, 0, &v->thread_id) : NULL;
  if (!v->thread) {
    if (self) FreeLibrary(self);
    if (v->wake) CloseHandle(v->wake);
    if (v->idle) CloseHandle(v->idle);
    DeleteCriticalSection(&v->cs);
    mem_free(v);
    return E_OUTOFMEMORY;
  }
  CoCreateFreeThreadedMarshaler((IUnknown *)&v->ISpVoice_iface, &v->ftm);
  module_lock();
  HRESULT hr = sv_QueryInterface(&v->ISpVoice_iface, riid, out);
  voice_release(v);
  return hr;
}
