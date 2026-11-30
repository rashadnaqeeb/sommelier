// nvda_thread_check.exe <path to nvdaControllerClient*.dll>: load the NVDA stand-in on a worker thread that
// then exits, as a mod loading Tolk off its main thread does, and check that NVDA's window outlives that
// thread. Then speak an SSML line with a reference outside the BMP, which should be heard as the emoji.
#include <stdbool.h>
#include <stdio.h>
#include <windows.h>

typedef unsigned long(__stdcall *fn_ssml_t)(const wchar_t *, int, int, unsigned char);

static HMODULE g_dll;

static DWORD WINAPI loader(LPVOID path) {
  g_dll = LoadLibraryA((const char *)path);
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: nvda_thread_check <path to nvdaControllerClient*.dll>\n");
    return 2;
  }
  HANDLE t = CreateThread(NULL, 0, loader, argv[1], 0, NULL);
  if (t == NULL) {
    printf("FAIL CreateThread: error %lu\n", GetLastError());
    return 1;
  }
  WaitForSingleObject(t, INFINITE);
  CloseHandle(t);
  if (g_dll == NULL) {
    printf("FAIL load %s\n", argv[1]);
    return 1;
  }
  Sleep(500);
  bool window = FindWindowW(L"wxWindowClassNR", L"NVDA") != NULL;
  fn_ssml_t ssml = (fn_ssml_t)(void *)GetProcAddress(g_dll, "nvdaController_speakSsml");
  unsigned long spoke = ssml != NULL ? ssml(L"<speak>Thread check &#128512;</speak>", -1, 0, 1) : 0;
  bool ok = window && spoke == 0;
  printf("%s window after the loading thread exited=%s speakSsml=%s%lu\n", ok ? "OK" : "FAIL",
         window ? "found" : "missing", ssml ? "" : "(none) ", spoke);
  Sleep(2500);  // let the line leave before the process goes
  return ok ? 0 : 1;
}
