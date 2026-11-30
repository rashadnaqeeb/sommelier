// nvda_check.exe <path to nvdaControllerClient*.dll> [text]: drive an NVDA controller client the way Tolk
// does (NVDA's window, then testIfRunning, then speech), and report each step. Under Wine with Sommelier
// installed, every step should pass with the stand-in and the text should be heard on the Mac.
#include <stdio.h>
#include <windows.h>

typedef unsigned long(__stdcall *fn_void_t)(void);
typedef unsigned long(__stdcall *fn_text_t)(const wchar_t *);
typedef unsigned long(__stdcall *fn_ssml_t)(const wchar_t *, int, int, unsigned char);

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: nvda_check <path to nvdaControllerClient*.dll> [text]\n");
    return 2;
  }
  wchar_t text[512] = L"NVDA check";
  if (argc > 2) MultiByteToWideChar(CP_UTF8, 0, argv[2], -1, text, 512);
  HMODULE dll = LoadLibraryA(argv[1]);
  if (dll == NULL) {
    printf("FAIL load %s: error %lu\n", argv[1], GetLastError());
    return 1;
  }
  fn_void_t test = (fn_void_t)(void *)GetProcAddress(dll, "nvdaController_testIfRunning");
  fn_text_t speak = (fn_text_t)(void *)GetProcAddress(dll, "nvdaController_speakText");
  fn_void_t cancel = (fn_void_t)(void *)GetProcAddress(dll, "nvdaController_cancelSpeech");
  fn_text_t braille = (fn_text_t)(void *)GetProcAddress(dll, "nvdaController_brailleMessage");
  fn_ssml_t ssml = (fn_ssml_t)(void *)GetProcAddress(dll, "nvdaController_speakSsml");
  if (!test || !speak || !cancel || !braille) {
    printf("FAIL missing a basic export\n");
    return 1;
  }
  // Tolk checks the window first, right after loading the DLL; give the stand-in's thread a moment, as a
  // game's startup would.
  HWND window = NULL;
  DWORD start = GetTickCount();
  while (window == NULL && GetTickCount() - start < 5000) {
    window = FindWindowW(L"wxWindowClassNR", L"NVDA");
    if (window == NULL) Sleep(25);
  }
  DWORD waited = GetTickCount() - start;
  unsigned long running = test();
  unsigned long spoke = speak(text);
  unsigned long brailled = braille(text);
  Sleep(300);
  unsigned long cancelled = cancel();
  unsigned long spoke_ssml = ssml ? ssml(L"<speak>SSML <break time=\"100ms\"/>says &quot;hi&quot; &amp; bye</speak>", -1, 0, 1) : 0;
  bool ok = window != NULL && running == 0 && spoke == 0 && brailled == 0 && cancelled == 0 && spoke_ssml == 0;
  printf("%s window=%s after %lu ms testIfRunning=%lu speakText=%lu braille=%lu cancel=%lu speakSsml=%s%lu\n", ok ? "OK" : "FAIL",
         window ? "found" : "missing", waited, running, spoke, brailled, cancelled, ssml ? "" : "(none) ", spoke_ssml);
  Sleep(2500);  // let the last line leave before the process goes
  FreeLibrary(dll);
  return ok ? 0 : 1;
}
