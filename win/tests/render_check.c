// Checks rendering through the helper: sml_render_* from the client core against a running helper.
// Built with the client core linked in, under Wine:
//   render_check [out folder]            every check; WAV files of the main renders go to the folder if given
//   render_check --expect unreachable    no helper on SOMMELIER_PORT: the render must say so
//   render_check --expect unsupported    a helper from before rendering: the render must say so (twice, and the
//                                        helper's log shows one connection: the client remembers)
//   render_check --speak <text>          speak the text (for listening to the helper's own voice)
// Exit code 0 when every check passed.
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "../common/sommelier_client.h"

static int g_failures;

static void check(bool ok, const char *what) {
  printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) ++g_failures;
}

typedef struct {
  unsigned char *data;
  uint32_t len, room;
  uint32_t pieces;
  uint32_t stop_after;  // abandon after this many pieces; 0 never
} capture;

static bool collect(void *context, const void *pcm, uint32_t bytes) {
  capture *c = (capture *)context;
  if (c->len + bytes > c->room) {
    uint32_t room = c->room ? c->room : 65536;
    while (room < c->len + bytes) room *= 2;
    c->data = (unsigned char *)realloc(c->data, room);
    c->room = room;
  }
  memcpy(c->data + c->len, pcm, bytes);
  c->len += bytes;
  c->pieces++;
  return c->stop_after == 0 || c->pieces < c->stop_after;
}

static const char *result_name(sml_render_result r) {
  switch (r) {
    case SML_RENDER_OK: return "ok";
    case SML_RENDER_UNREACHABLE: return "unreachable";
    case SML_RENDER_UNSUPPORTED: return "unsupported";
    case SML_RENDER_FAILED: return "failed";
    case SML_RENDER_ABANDONED: return "abandoned";
    case SML_RENDER_BROKEN: return "broken";
  }
  return "?";
}

static double seconds(const capture *c, const sml_pcm_format *f) {
  return (double)c->len / (f->bits_per_sample / 8 * f->channels) / f->samples_per_sec;
}

// The loudest sample as a fraction of full scale.
static double peak(const capture *c, const sml_pcm_format *f) {
  int best = 0;
  if (f->bits_per_sample == 16) {
    for (uint32_t i = 0; i + 1 < c->len; i += 2) {
      int v = abs((int)(short)(c->data[i] | (c->data[i + 1] << 8)));
      if (v > best) best = v;
    }
    return best / 32767.0;
  }
  for (uint32_t i = 0; i < c->len; ++i) {
    int v = abs((int)c->data[i] - 128);
    if (v > best) best = v;
  }
  return best / 127.0;
}

static void write_wav(const char *folder, const char *name, const capture *c, const sml_pcm_format *f) {
  if (folder == NULL) return;
  char path[MAX_PATH];
  snprintf(path, sizeof path, "%s\\%s", folder, name);
  FILE *out = fopen(path, "wb");
  if (out == NULL) {
    printf("  cannot write %s\n", path);
    return;
  }
  uint32_t block = f->bits_per_sample / 8 * f->channels;
  struct {
    char riff[4];
    uint32_t size;
    char wave[4], fmt[4];
    uint32_t fmt_size;
    uint16_t tag, channels;
    uint32_t rate, bytes_per_sec;
    uint16_t block, bits;
    char data[4];
    uint32_t data_size;
  } h = {{'R', 'I', 'F', 'F'}, 36 + c->len, {'W', 'A', 'V', 'E'}, {'f', 'm', 't', ' '}, 16, 1, f->channels,
         f->samples_per_sec, f->samples_per_sec * block, (uint16_t)block, f->bits_per_sample, {'d', 'a', 't', 'a'},
         c->len};
  fwrite(&h, sizeof h, 1, out);
  fwrite(c->data, 1, c->len, out);
  fclose(out);
  printf("  wrote %s\n", path);
}

static sml_render_result render(const wchar_t *text, const wchar_t *voice, int rate, sml_pcm_format f, capture *c,
                                DWORD *ms) {
  memset(c, 0, sizeof *c);
  DWORD start = GetTickCount();
  sml_render_result r = sml_render_utf16(text, voice, rate, &f, collect, c);
  if (ms) *ms = GetTickCount() - start;
  return r;
}

static const wchar_t kLine[] = L"Hello from Sommelier. This line was rendered on the Mac and sent back to Windows.";

typedef struct {
  const wchar_t *text;
  sml_render_result result;
  uint32_t len;
} thread_job;

static DWORD WINAPI render_thread(void *arg) {
  thread_job *job = (thread_job *)arg;
  sml_pcm_format f = {22050, 16, 1};
  capture c;
  job->result = render(job->text, NULL, 0, f, &c, NULL);
  job->len = c.len;
  free(c.data);
  return 0;
}

int main(int argc, char **argv) {
  sml_attach();
  if (argc == 3 && strcmp(argv[1], "--speak") == 0) {
    bool ok = sml_speak_utf8(argv[2], (uint32_t)strlen(argv[2]));
    check(ok, "the helper took the line");
    return g_failures ? 1 : 0;
  }
  if (argc == 3 && strcmp(argv[1], "--expect") == 0) {
    sml_render_result want = strcmp(argv[2], "unreachable") == 0 ? SML_RENDER_UNREACHABLE : SML_RENDER_UNSUPPORTED;
    sml_pcm_format f = {22050, 16, 1};
    capture c;
    DWORD ms;
    sml_render_result r = render(kLine, NULL, 0, f, &c, &ms);
    printf("  render: %s in %lu ms\n", result_name(r), (unsigned long)ms);
    check(r == want, "the render reports the helper it found");
    // Asked again, the same answer; an older helper is not asked twice (its log shows one connection).
    r = render(kLine, NULL, 0, f, &c, &ms);
    printf("  again: %s in %lu ms\n", result_name(r), (unsigned long)ms);
    check(r == want, "a second render reports the same");
    return g_failures ? 1 : 0;
  }
  const char *folder = argc > 1 ? argv[1] : NULL;
  capture c;
  DWORD ms;
  sml_render_result r;

  // The same line in three formats: the same length of speech in each.
  sml_pcm_format formats[] = {{22050, 16, 1}, {8000, 8, 2}, {48000, 16, 2}, {11025, 8, 1}};
  const char *names[] = {"render_22k_16_mono.wav", "render_8k_8_stereo.wav", "render_48k_16_stereo.wav",
                         "render_11k_8_mono.wav"};
  double first = 0;
  for (int i = 0; i < 4; ++i) {
    r = render(kLine, NULL, 0, formats[i], &c, &ms);
    double s = seconds(&c, &formats[i]), p = peak(&c, &formats[i]);
    printf("  %lu Hz %u-bit %u ch: %s, %lu bytes in %lu pieces, %.2f s of audio, peak %.2f, %lu ms\n",
           (unsigned long)formats[i].samples_per_sec, formats[i].bits_per_sample, formats[i].channels,
           result_name(r), (unsigned long)c.len, (unsigned long)c.pieces, s, p, (unsigned long)ms);
    if (i == 0) first = s;
    char what[96];
    snprintf(what, sizeof what, "render %lu Hz %u-bit %u ch", (unsigned long)formats[i].samples_per_sec,
             formats[i].bits_per_sample, formats[i].channels);
    // Lengths depend on the Spoken Content voice and rate; at a fast screen reader rate this line is under a second.
    check(r == SML_RENDER_OK && s > 0.2 && p > 0.1 && c.len % (formats[i].bits_per_sample / 8 * formats[i].channels) == 0,
          what);
    if (i > 0) check(s > first * 0.99 && s < first * 1.01, "  same length as at 22050 Hz");
    write_wav(folder, names[i], &c, &formats[i]);
    free(c.data);
  }

  // Rate: SAPI's -10 is a third of the speed of 0, -5 about 1/1.73; 10 is three times as fast, or as fast as the
  // voice goes. The first rate other than 0 waits while the helper measures the voice.
  double lengths[4];
  int rates[4] = {-10, -5, 0, 10};
  for (int i = 0; i < 4; ++i) {
    r = render(kLine, NULL, rates[i], formats[0], &c, &ms);
    lengths[i] = seconds(&c, &formats[0]);
    printf("  rate %d: %s, %.2f s in %lu ms\n", rates[i], result_name(r), lengths[i], (unsigned long)ms);
    if (rates[i] == 10) write_wav(folder, "render_rate_10.wav", &c, &formats[0]);
    free(c.data);
  }
  printf("  slower by %.2f at -10 and %.2f at -5, faster by %.2f at 10\n", lengths[0] / lengths[2],
         lengths[1] / lengths[2], lengths[2] / lengths[3]);
  check(lengths[0] / lengths[2] > 2.4 && lengths[0] / lengths[2] < 3.6, "rate -10 is about a third of the speed");
  check(lengths[1] / lengths[2] > 1.4 && lengths[1] / lengths[2] < 2.1, "rate -5 is about 1/1.73 of the speed");
  check(lengths[2] / lengths[3] > 1.4, "rate 10 is faster");

  // Bad formats are refused, and the connection stays usable.
  sml_pcm_format bad[] = {{22050, 24, 1}, {22050, 16, 3}, {1000, 16, 1}};
  for (int i = 0; i < 3; ++i) {
    r = render(kLine, NULL, 0, bad[i], &c, NULL);
    free(c.data);
    char what[96];
    snprintf(what, sizeof what, "refuses %lu Hz %u-bit %u ch (%s)", (unsigned long)bad[i].samples_per_sec,
             bad[i].bits_per_sample, bad[i].channels, result_name(r));
    check(r == SML_RENDER_FAILED, what);
  }
  r = render(L"Still here.", NULL, 0, formats[0], &c, NULL);
  check(r == SML_RENDER_OK && c.len > 0, "renders after a refusal");
  free(c.data);

  // Blank text: an empty answer.
  r = render(L"   ", NULL, 0, formats[0], &c, NULL);
  check(r == SML_RENDER_OK && c.len == 0, "blank text renders to nothing");
  free(c.data);

  // Voices: by name, and an unknown one falls back.
  r = render(L"This is Samantha, if she is installed.", L"Samantha", 0, formats[0], &c, NULL);
  check(r == SML_RENDER_OK && c.len > 0, "renders with a voice named Samantha");
  write_wav(folder, "render_samantha.wav", &c, &formats[0]);
  free(c.data);
  r = render(L"No such voice, so the default.", L"No Such Voice", 0, formats[0], &c, NULL);
  check(r == SML_RENDER_OK && c.len > 0, "an unknown voice renders with the default");
  free(c.data);

  // Abandoning partway, then rendering again.
  memset(&c, 0, sizeof c);
  c.stop_after = 1;
  sml_pcm_format big = {48000, 16, 2};
  r = sml_render_utf16(kLine, NULL, 0, &big, collect, &c);
  check(r == SML_RENDER_ABANDONED, "a sink can abandon a render");
  free(c.data);
  r = render(L"After abandoning.", NULL, 0, formats[0], &c, NULL);
  check(r == SML_RENDER_OK && c.len > 0, "renders after an abandoned render");
  free(c.data);

  // Speaking does not hold up rendering: queue a long line, then render.
  sml_speak_utf8("Speaking and rendering at the same time. This sentence is spoken while a different one is rendered.",
                 (uint32_t)strlen("Speaking and rendering at the same time. This sentence is spoken while a different one is rendered."));
  r = render(L"Rendered while speaking.", NULL, 0, formats[0], &c, &ms);
  printf("  render while speaking: %s in %lu ms\n", result_name(r), (unsigned long)ms);
  check(r == SML_RENDER_OK && c.len > 0 && ms < 1500, "renders while the helper speaks, without waiting for it");
  free(c.data);

  // Two threads at once: both answered.
  thread_job jobs[2] = {{L"The first thread's line.", SML_RENDER_BROKEN, 0},
                        {L"The second thread's line, a little longer.", SML_RENDER_BROKEN, 0}};
  HANDLE threads[2];
  for (int i = 0; i < 2; ++i) threads[i] = CreateThread(NULL, 0, render_thread, &jobs[i], 0, NULL);
  WaitForMultipleObjects(2, threads, TRUE, 30000);
  check(jobs[0].result == SML_RENDER_OK && jobs[1].result == SML_RENDER_OK && jobs[0].len > 0 &&
            jobs[1].len > jobs[0].len,
        "two threads rendering at once");

  // A long text: AVSpeech renders it in pieces of a few sentences, and every piece must come back.
  static char long_text[SML_MAX_TEXT_BYTES + 1];
  const char *sentence = "This is a long text, rendered in one request. ";
  r = sml_render_utf8(sentence, (uint32_t)strlen(sentence), NULL, 0, 0, &formats[0], collect, memset(&c, 0, sizeof c));
  double one = seconds(&c, &formats[0]);
  free(c.data);
  uint32_t n = 0, count = 0;
  while (n + strlen(sentence) <= SML_MAX_TEXT_BYTES / 8) {
    memcpy(long_text + n, sentence, strlen(sentence));
    n += (uint32_t)strlen(sentence);
    ++count;
  }
  memset(&c, 0, sizeof c);
  DWORD start = GetTickCount();
  r = sml_render_utf8(long_text, n, NULL, 0, 0, &formats[0], collect, &c);
  ms = GetTickCount() - start;
  printf("  %lu sentences: %s, %.1f s of audio in %lu ms; one sentence is %.2f s\n", (unsigned long)count,
         result_name(r), seconds(&c, &formats[0]), (unsigned long)ms, one);
  check(r == SML_RENDER_OK && seconds(&c, &formats[0]) > one * count * 0.8, "a long text comes back whole");
  free(c.data);

  printf("%s\n", g_failures ? "SOME CHECKS FAILED" : "all checks passed");
  return g_failures ? 1 : 0;
}
