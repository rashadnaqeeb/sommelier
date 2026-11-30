// sommelier_sapi.dll: SAPI 5 for Windows programs under Wine, speaking through the Sommelier helper on the Mac.
// See CLAUDE.md, SAPI.
//
// What it brings, each in place of Wine's (a COM TreatAs key on Wine's CLSID) or where Wine has nothing:
// - SpVoice (voice.c): ISpVoice and the dual ISpeechVoice, with connection-point events. Speech to the default
//   output goes to the helper as text, for the screen reader or the system voice; speech to a stream is rendered
//   by the helper and written into it.
// - SpMemoryStream and SpFileStream (stream.c).
// - a voice engine, ISpTTSEngine (engine.c), for System.Speech, which hosts engines itself.
// - automation objects for the voice list, a voice, its status and audio formats (automation.c).
// - a corrected SpeechLib type library (typelib/speechlib.tlb, in the DLL as TYPELIB 1) for their type information.
// Voice tokens, categories and their enumeration stay Wine's. DllRegisterServer (main.c) sets all of this up in
// one registry view; `sommelier bottle` runs it in both.
//
// No C runtime: like every Sommelier DLL it must load into a game without pulling anything else in.
#ifndef SOMMELIER_SAPI_PRIVATE_H
#define SOMMELIER_SAPI_PRIVATE_H

#define COBJMACROS
#define CINTERFACE
#include <windows.h>
#include <ole2.h>
#include <olectl.h>
#include <sapi.h>
#include <stdbool.h>
#include <stdint.h>
#include "../common/sommelier_client.h"

// SAPI's errors (sapierror.h is not in mingw-w64).
#define SPERR_UNINITIALIZED ((HRESULT)0x80045001L)
#define SPERR_NOT_FOUND ((HRESULT)0x8004503AL)

// Sommelier's classes and type library.
extern const GUID CLSID_SommelierVoice;
extern const GUID CLSID_SommelierMemoryStream;
extern const GUID CLSID_SommelierFileStream;
extern const GUID CLSID_SommelierEngine;
extern const GUID LIBID_SommelierSpeechLib;
// SAPI GUIDs that sapi.lib, not libuuid, defines.
extern const GUID SPDFID_WaveFormatEx_;
extern const GUID SPDFID_Text_;
extern const GUID DIID_ISpeechVoiceEvents_;
extern const GUID IID_ISpTTSEngine_;
// A private interface on Sommelier's token wrappers: the ISpObjectToken inside (QueryInterface returns it AddRef'd,
// breaking COM identity on purpose; only Sommelier asks for it).
extern const GUID IID_SommelierInnerToken;

extern HINSTANCE g_module;

// Objects alive and server locks, for DllCanUnloadNow.
void module_lock(void);
void module_unlock(void);

// ---- small helpers (main.c) ----
void *mem_alloc(SIZE_T bytes);
void *mem_zalloc(SIZE_T bytes);
void *mem_realloc(void *p, SIZE_T bytes);
void mem_free(void *p);
int wstr_len(const WCHAR *s);
WCHAR *wstr_dup(const WCHAR *s, int len);   // heap; len < 0 for the whole string
bool wstr_ieq(const WCHAR *a, const WCHAR *b);
void sapi_log(const char *format, ...);    // with SOMMELIER_DEBUG set, to OutputDebugString

// ---- type information from the DLL's own type library (main.c) ----
HRESULT typeinfo_get(REFGUID guid, ITypeInfo **out);
// IDispatch for a dual interface: iface is the interface pointer, iid its interface.
HRESULT disp_GetTypeInfo(REFIID iid, UINT index, ITypeInfo **out);
HRESULT disp_GetIDsOfNames(REFIID iid, LPOLESTR *names, UINT count, DISPID *ids);
HRESULT disp_Invoke(REFIID iid, void *iface, DISPID id, WORD flags, DISPPARAMS *params, VARIANT *result,
                    EXCEPINFO *excep, UINT *arg_err);

// ---- audio formats (stream.c) ----
// A stream's format, shared with the ISpeechAudioFormat objects that read and change it.
typedef struct {
  CRITICAL_SECTION *lock;
  GUID id;              // SPDFID_WaveFormatEx_, SPDFID_Text_ or GUID_NULL
  WAVEFORMATEX wfx;     // when id is SPDFID_WaveFormatEx_
} FormatSlot;

bool saft_to_wfx(SpeechAudioFormatType type, WAVEFORMATEX *wfx);
SpeechAudioFormatType wfx_to_saft(const GUID *id, const WAVEFORMATEX *wfx);
HRESULT audio_format_create(IUnknown *owner, FormatSlot *slot, ISpeechAudioFormat **out);
HRESULT wave_format_create(const WAVEFORMATEX *wfx, ISpeechWaveFormatEx **out);
bool wave_format_read(ISpeechWaveFormatEx *w, WAVEFORMATEX *wfx);
HRESULT memory_stream_create(REFIID riid, void **out);
HRESULT file_stream_create(REFIID riid, void **out);
// SpVoice.AudioOutputStream while speech goes to the default output: a stand-in for SAPI's audio device, with the
// given format (default_wfx when NULL). Handed back to a voice, it means the default output.
HRESULT default_output_create(const WAVEFORMATEX *wfx, ISpeechBaseStream **out);
bool is_default_output(IUnknown *any);

// ---- tokens and the other automation objects (automation.c) ----
HRESULT token_wrap(ISpObjectToken *token, ISpeechObjectToken **out);
ISpObjectToken *token_unwrap(IUnknown *any);    // AddRef'd, or NULL
// The tokens of a category, optionally matching SAPI attribute strings ("Gender=Female;Language=409"). With
// voices_only, tokens that name no engine (Wine's "Wine Default Voice") are left out.
HRESULT category_tokens(const WCHAR *category, const WCHAR *required, const WCHAR *optional, bool voices_only,
                        ISpeechObjectTokens **out);
HRESULT category_default(const WCHAR *category, bool voices_only, ISpObjectToken **out);
HRESULT token_attribute(ISpObjectToken *token, const WCHAR *name, WCHAR **value);   // CoTaskMem
bool token_has_engine(ISpObjectToken *token);
HRESULT voice_status_create(const SPVOICESTATUS *status, const WCHAR *bookmark, ISpeechVoiceStatus **out);

// ---- the voice and the engine ----
HRESULT voice_create(REFIID riid, void **out);
void voice_detach(void);   // DllMain, when the DLL is unloaded
HRESULT engine_create(REFIID riid, void **out);
// The name a voice token is rendered with ('R' frames; the helper maps it through voices.txt): its Name attribute,
// or its description when it has none; an empty string for Sommelier's own voice, which is the Spoken Content voice.
WCHAR *voice_name_for(ISpObjectToken *token);   // heap

// ---- text (text.c) ----
// What to say for a Speak call: SAPI XML and SSML tags stripped, entities decoded, when the flags or the text say
// it is XML. Heap; NULL on failure.
WCHAR *speech_text(const WCHAR *text, DWORD flags);
// A text file's contents (SPF_IS_FILENAME): UTF-16 with a byte order mark, UTF-8, or the ANSI code page.
WCHAR *file_text(const WCHAR *path);

// Speech rendered by the helper in the format given, scaled by volume (0 to 100), and handed to write, for the voice
// (into a stream) and the engine (to its site). Stops early when aborted says so.
typedef bool (*abort_check)(void *context);
typedef HRESULT (*write_fn)(void *context, const void *data, ULONG bytes, ULONG *written);
HRESULT render_to(write_fn write, void *write_context, const WAVEFORMATEX *wfx, const WCHAR *text, const WCHAR *voice,
                  int rate, int volume, abort_check aborted, void *abort_context, ULONGLONG *written);
// Speak aloud through the helper and wait until it is said, or aborted (which stops it).
void say_and_wait(const WCHAR *text, abort_check aborted, void *context);

#endif
