// What to say for a Speak call, and saying or rendering it through the helper. See sapi_private.h.
#include "sapi_private.h"

#define SPERR_UNSUPPORTED_FORMAT_ ((HRESULT)0x80045003L)

static bool is_space(WCHAR c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; }

// An entity at text (just after the '&'): the character, and how many characters it took up to and with the ';'.
static int entity(const WCHAR *text, WCHAR *out) {
  static const struct {
    const WCHAR *name;
    WCHAR c;
  } names[] = {{L"lt;", L'<'}, {L"gt;", L'>'}, {L"amp;", L'&'}, {L"quot;", L'"'}, {L"apos;", L'\''}, {L"nbsp;", L' '}};
  for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) {
    int n = wstr_len(names[i].name), k;
    for (k = 0; k < n && text[k] == names[i].name[k]; ++k) {
    }
    if (k == n) {
      *out = names[i].c;
      return n;
    }
  }
  if (text[0] == L'#') {
    unsigned long v = 0;
    int k = 1;
    bool hex = text[1] == L'x' || text[1] == L'X';
    if (hex) ++k;
    int start = k;
    for (;; ++k) {
      WCHAR c = text[k];
      if (c >= L'0' && c <= L'9')
        v = v * (hex ? 16 : 10) + (c - L'0');
      else if (hex && c >= L'a' && c <= L'f')
        v = v * 16 + (c - L'a' + 10);
      else if (hex && c >= L'A' && c <= L'F')
        v = v * 16 + (c - L'A' + 10);
      else
        break;
      if (v > 0xffff) return 0;
    }
    if (k > start && text[k] == L';' && v > 0) {
      *out = (WCHAR)v;
      return k + 1;
    }
  }
  return 0;
}

WCHAR *speech_text(const WCHAR *text, DWORD flags) {
  int len = wstr_len(text);
  WCHAR *out = mem_alloc((SIZE_T)(len + 1) * sizeof(WCHAR));
  if (!out) return NULL;
  bool xml;
  if (flags & SPF_IS_XML)
    xml = true;
  else if (flags & SPF_IS_NOT_XML)
    xml = false;
  else {
    int i = 0;
    while (i < len && is_space(text[i])) ++i;
    xml = i < len && text[i] == L'<';
  }
  int o = 0;
  for (int i = 0; i < len; ++i) {
    WCHAR c = text[i];
    if (xml && c == L'<') {
      // A tag (or a comment, or <![CDATA[...]]>, whose text is spoken): skip it, quoted values included, leaving a
      // space so the words either side stay apart.
      if (i + 8 < len && text[i + 1] == L'!' && text[i + 2] == L'[' && text[i + 3] == L'C') {
        int j = i + 9;
        while (j + 2 < len && !(text[j] == L']' && text[j + 1] == L']' && text[j + 2] == L'>')) out[o++] = text[j++];
        i = j + 2;
        continue;
      }
      WCHAR quote = 0;
      int j = i + 1;
      for (; j < len; ++j) {
        if (quote) {
          if (text[j] == quote) quote = 0;
        } else if (text[j] == L'"' || text[j] == L'\'') {
          quote = text[j];
        } else if (text[j] == L'>') {
          break;
        }
      }
      i = j;
      if (o > 0 && !is_space(out[o - 1])) out[o++] = L' ';
      continue;
    }
    if (xml && c == L'&') {
      WCHAR e;
      int n = entity(text + i + 1, &e);
      if (n > 0) {
        out[o++] = e;
        i += n;
        continue;
      }
    }
    out[o++] = c;
  }
  out[o] = 0;
  return out;
}

WCHAR *file_text(const WCHAR *path) {
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE) return NULL;
  DWORD size = GetFileSize(f, NULL), got = 0;
  BYTE *data = size != INVALID_FILE_SIZE && size < 4 * 1024 * 1024 ? mem_alloc(size + 2) : NULL;
  bool ok = data && ReadFile(f, data, size, &got, NULL) && got == size;
  CloseHandle(f);
  if (!ok) {
    mem_free(data);
    return NULL;
  }
  WCHAR *text = NULL;
  if (size >= 2 && data[0] == 0xff && data[1] == 0xfe) {
    text = wstr_dup((const WCHAR *)(data + 2), (int)(size - 2) / 2);
  } else {
    UINT cp = CP_UTF8;
    DWORD skip = size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf ? 3 : 0;
    int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, (char *)data + skip, (int)(size - skip), NULL, 0);
    if (n <= 0 && size > skip) {
      cp = CP_ACP;
      n = MultiByteToWideChar(cp, 0, (char *)data + skip, (int)(size - skip), NULL, 0);
    }
    text = mem_alloc((SIZE_T)(n + 1) * sizeof(WCHAR));
    if (text) {
      if (n > 0) MultiByteToWideChar(cp, 0, (char *)data + skip, (int)(size - skip), text, n);
      text[n > 0 ? n : 0] = 0;
    }
  }
  mem_free(data);
  return text;
}

// ---- rendering into a stream ----

typedef struct {
  write_fn write;
  void *write_context;
  int volume;
  int bits;
  abort_check aborted;
  void *context;
  ULONGLONG written;
  HRESULT hr;
  BYTE *scaled;   // room for one piece scaled by volume
  uint32_t scaled_room;
} RenderSink;

static bool render_sink(void *context, const void *pcm, uint32_t bytes) {
  RenderSink *s = context;
  if (s->aborted && s->aborted(s->context)) return false;
  const void *data = pcm;
  if (s->volume < 100) {
    if (bytes > s->scaled_room) {
      BYTE *room = mem_realloc(s->scaled, bytes);
      if (!room) {
        s->hr = E_OUTOFMEMORY;
        return false;
      }
      s->scaled = room;
      s->scaled_room = bytes;
    }
    if (s->bits == 16) {
      const short *in = pcm;
      short *o = (short *)s->scaled;
      for (uint32_t i = 0; i < bytes / 2; ++i) o[i] = (short)(in[i] * s->volume / 100);
    } else {
      const BYTE *in = pcm;
      for (uint32_t i = 0; i < bytes; ++i) s->scaled[i] = (BYTE)((in[i] - 128) * s->volume / 100 + 128);
    }
    data = s->scaled;
  }
  ULONG w = 0;
  HRESULT hr = s->write(s->write_context, data, bytes, &w);
  s->written += w;
  if (FAILED(hr)) {
    s->hr = hr;
    return false;
  }
  return true;
}

static bool pcm_format(const WAVEFORMATEX *wfx, sml_pcm_format *f) {
  if (!wfx) return false;
  bool pcm = wfx->wFormatTag == WAVE_FORMAT_PCM;
  if (wfx->wFormatTag == 0xfffe /* WAVE_FORMAT_EXTENSIBLE */ && wfx->cbSize >= 22) {
    // SubFormat KSDATAFORMAT_SUBTYPE_PCM: {00000001-0000-0010-8000-00aa00389b71}
    const BYTE *sub = (const BYTE *)wfx + sizeof(WAVEFORMATEX) + 6;
    static const BYTE pcm_guid[16] = {1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
    pcm = memcmp(sub, pcm_guid, 16) == 0;
  }
  if (!pcm || (wfx->wBitsPerSample != 8 && wfx->wBitsPerSample != 16) || (wfx->nChannels != 1 && wfx->nChannels != 2) ||
      wfx->nSamplesPerSec < 4000 || wfx->nSamplesPerSec > 192000)
    return false;
  f->samples_per_sec = wfx->nSamplesPerSec;
  f->bits_per_sample = wfx->wBitsPerSample;
  f->channels = wfx->nChannels;
  return true;
}

HRESULT render_to(write_fn write, void *write_context, const WAVEFORMATEX *wfx, const WCHAR *text, const WCHAR *voice,
                  int rate, int volume, abort_check aborted, void *context, ULONGLONG *written) {
  sml_pcm_format format;
  if (!pcm_format(wfx, &format)) {
    sapi_log("cannot render into a stream of format tag %u, %u bits, %u channels, %lu Hz", wfx ? wfx->wFormatTag : 0,
             wfx ? wfx->wBitsPerSample : 0, wfx ? wfx->nChannels : 0, wfx ? wfx->nSamplesPerSec : 0);
    return SPERR_UNSUPPORTED_FORMAT_;
  }
  RenderSink sink = {write, write_context, volume < 0 ? 0 : volume > 100 ? 100 : volume, format.bits_per_sample, aborted, context, 0,
                     S_OK, NULL, 0};
  sml_render_result r = sml_render_utf16(text, voice, rate, &format, render_sink, &sink);
  mem_free(sink.scaled);
  if (written) *written = sink.written;
  switch (r) {
    case SML_RENDER_OK:
      return S_OK;
    case SML_RENDER_ABANDONED:
      return sink.hr;   // S_OK when the caller aborted
    case SML_RENDER_UNREACHABLE:
    case SML_RENDER_UNSUPPORTED:
      sapi_log("no helper that can render; the stream gets no audio");
      return S_OK;      // a dead helper means silence, not a failing game
    default:
      sapi_log("the helper could not render a line (%d)", (int)r);
      return E_FAIL;
  }
}

void say_and_wait(const WCHAR *text, abort_check aborted, void *context) {
  if (!sml_say_utf16(text)) return;
  for (int tick = 1;; ++tick) {
    Sleep(10);
    if (aborted && aborted(context)) {
      sml_say_stop();
      return;
    }
    if (tick % 5 == 0 && sml_said()) return;
  }
}
