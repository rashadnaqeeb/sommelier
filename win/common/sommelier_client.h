// The Sommelier client core, shared by every Windows-side stand-in (the Prism forwarder, the NVDA client).
//
// It finds the Mac helper through its marker file, connects to it over localhost and sends it frames. It
// imports only kernel32 and uses no C runtime, so a DLL built on it loads into a game without pulling anything
// else in; Winsock is loaded on the first speak or stop. Reason: gdaccess (Grim Dawn) installs its Detours
// hooks right after starting Prism, suspending every other thread, and it hung under CrossOver whenever a
// bridge had pulled Winsock and the UCRT into the process during Prism's startup. Checking availability is a
// file check, never a connection.
//
// Wire format, one frame per message: 1 byte type, 4 byte little-endian payload length, payload.
//   'A' the helper's token, first on every connection (the helper drops a connection without it)
//   'S' speak, payload UTF-8 text, queued behind anything already speaking
//   'X' stop, no payload; also clears the queue
//   'V' this client's protocol version, answered with the helper's version and what it can do (render
//       connection only; the speaking connection never reads)
//   'R' render text to PCM, answered with 'P' pieces of PCM or 'E' (render connection only; see sml_render_*)
//   'Q' whether the 'S' and 'X' sent before it on this connection are done, answered with 'Q' and a u32, 0 when
//       they are (render connection only; see sml_say_*)
// The port is 47800 unless SOMMELIER_PORT says otherwise. The helper marks itself as listening with
// ~/Library/Application Support/Sommelier/listening-<port>, found through Wine's WINEHOMEDIR. The file holds
// "<pid> <token>" and the helper touches it every two seconds; one older than SML_MARKER_FRESH_SECONDS is a
// helper that died, and no connection is tried until a new one is up.
//
// Never blocks the game for long: a connect gives up after 250 ms, a send after a second, and a dead helper
// costs nothing but a file check.
#ifndef SOMMELIER_CLIENT_H
#define SOMMELIER_CLIENT_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

#define SML_MAX_TEXT_BYTES (16 * 1024)  // the helper's limit too; longer text is cut at a character boundary

// From DllMain: sml_attach on DLL_PROCESS_ATTACH; sml_detach on DLL_PROCESS_DETACH, passing its reserved
// argument (nonzero at process exit, when the connection is left for the system to close).
void sml_attach(void);
void sml_detach(void *reserved);

// Whether Sommelier is installed for this Mac user (its sommelier-run is in place), or a helper is listening
// right now. Speech libraries pick their backend once, at startup; answering yes whenever Sommelier is
// installed means speech comes back as soon as a helper is up (sommelier-run restarts one that died),
// instead of the game staying silent for the rest of the session.
bool sml_installed(void);

// Speak UTF-8 text, queued. Text longer than SML_MAX_TEXT_BYTES is cut. False if the helper could not be
// reached.
bool sml_speak_utf8(const char *text, uint32_t len);

// Speak UTF-16 text, queued, converted to UTF-8.
bool sml_speak_utf16(const wchar_t *text);

// Stop speaking and clear the queue.
bool sml_stop(void);

// Rendering: speech as PCM for the caller to play or store, from the Mac system voice, whatever is speaking.
// Separate from speaking on both sides: a render does not wait behind queued speech, and does not stop it.
typedef struct {
  uint32_t samples_per_sec;  // 4000 to 192000
  uint16_t bits_per_sample;  // 8 (unsigned) or 16 (signed)
  uint16_t channels;         // 1, or 2 (the voice on both)
} sml_pcm_format;

// Takes the PCM in order, in pieces of whole sample frames. Return false to abandon the render.
typedef bool (*sml_pcm_sink)(void *context, const void *pcm, uint32_t bytes);

typedef enum {
  SML_RENDER_OK = 0,
  SML_RENDER_UNREACHABLE,  // no helper is running, or it did not answer when asked what it can do
  SML_RENDER_UNSUPPORTED,  // the helper is from before rendering
  SML_RENDER_FAILED,       // the helper could not render this text, or the arguments were bad
  SML_RENDER_ABANDONED,    // the sink returned false
  SML_RENDER_BROKEN,       // the connection failed partway through the answer, or timed out
} sml_render_result;

// Render text and pass the PCM to the sink, on the calling thread, before returning. voice: a Windows voice name
// the helper's voices.txt maps, an AVSpeech voice name ("Samantha") or identifier, or NULL or empty for the
// Sommelier voice (Spoken Content's unless voices.txt says otherwise); one that is not installed gets the
// Sommelier voice. rate: SAPI's -10 to 10, 0 being the voice's own rate (voices.txt's, else Spoken Content's). The leading and
// trailing silence is trimmed. Renders from different threads take turns; speaking does not wait for them.
sml_render_result sml_render_utf16(const wchar_t *text, const wchar_t *voice, int rate, const sml_pcm_format *format,
                                   sml_pcm_sink sink, void *context);
sml_render_result sml_render_utf8(const char *text, uint32_t text_len, const char *voice, uint32_t voice_len,
                                  int rate, const sml_pcm_format *format, sml_pcm_sink sink, void *context);

// Speech a caller waits for: SAPI's synchronous Speak, WaitUntilDone and end-of-stream events. Sent on the render
// connection, so a stop always arrives before the line after it and sml_said is answered after both. Queued
// behind other speech, like sml_speak_utf16. A helper from before speech status gets them on the speaking
// connection, and sml_said estimates from the length of the text instead.
bool sml_say_utf16(const wchar_t *text);
bool sml_say_stop(void);
// Whether everything this process said with sml_say_utf16 has been spoken, or stopped. The helper knows for the
// system voice, and for a screen reader that reports when it is speaking; for any other it estimates. True when no
// helper is running.
bool sml_said(void);

// With SOMMELIER_DEBUG set in the environment, pass a line to OutputDebugString (WINEDEBUG=+debugstr shows
// it); otherwise nothing.
void sml_debug(const char *line);

// Small helpers for code that has no C runtime.
uint32_t sml_strlen(const char *s);  // stops counting past SML_MAX_TEXT_BYTES
void sml_zero(void *dst, uint32_t n);
void sml_copy(void *dst, const void *src, uint32_t n);

#endif
