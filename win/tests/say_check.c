/* Speech a caller waits for (sml_say_utf16, sml_said), against a helper (SOMMELIER_PORT picks it): each line is
   said and waited for, and the time it took is printed next to its length. Then a long line is stopped partway,
   which must be over at once. Speaks aloud, through the screen reader or the system voice. Against a helper from
   before speech status, the waits are the client core's estimate (about 17 characters a second).
   Usage: say_check.exe [--expect unreachable]   (with it: no helper is running, and nothing waits) */
#include <stdio.h>
#include <string.h>
#include "../common/sommelier_client.h"

static double now_ms(void) {
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return c.QuadPart * 1000.0 / f.QuadPart;
}

static double say_and_wait(const wchar_t *text) {
  double t = now_ms();
  if (!sml_say_utf16(text)) return -1;
  while (!sml_said()) Sleep(20);
  return now_ms() - t;
}

int main(int argc, char **argv) {
  sml_attach();
  if (argc > 2 && strcmp(argv[1], "--expect") == 0 && strcmp(argv[2], "unreachable") == 0) {
    bool said = sml_say_utf16(L"Nobody hears this.");
    bool done = sml_said();
    printf("%s: no helper, the line is not sent and nothing is left to wait for\n", !said && done ? "PASS" : "FAIL");
    return !said && done ? 0 : 1;
  }
  static const wchar_t *lines[] = {
      L"One.",
      L"Two short words, then a few more.",
      L"A longer line, of about a hundred characters, to see how the wait grows with the length of the text.",
  };
  int failures = 0;
  for (unsigned i = 0; i < sizeof lines / sizeof *lines; ++i) {
    double ms = say_and_wait(lines[i]);
    printf("%3u characters: %6.0f ms\n", (unsigned)wcslen(lines[i]), ms);
    if (ms < 0) failures++;
  }
  double t = now_ms();
  sml_say_utf16(L"A line that is stopped soon after it starts, long enough that it would otherwise take several seconds "
                L"to say in full.");
  Sleep(400);
  sml_say_stop();
  while (!sml_said()) Sleep(20);
  double stopped = now_ms() - t - 400;
  printf("stopped line over %.0f ms after the stop\n", stopped);
  if (stopped > 300) {
    printf("FAIL a stopped line should be over at once\n");
    failures++;
  }
  printf("%d failures\n", failures);
  return failures != 0;
}
