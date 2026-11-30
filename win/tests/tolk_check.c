// tolk_check.exe <path to Tolk.dll> [text]: drive Tolk the way a mod does, with the NVDA stand-in beside
// Tolk.dll (added to the DLL search path, as mods do with SetDllDirectory). Reports the reader Tolk picks
// right after loading and again a second later, and speaks once each time.
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

typedef void(__cdecl *load_t)(void);
typedef void(__cdecl *try_sapi_t)(bool);
typedef const wchar_t *(__cdecl *detect_t)(void);
typedef bool(__cdecl *output_t)(const wchar_t *, bool);

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: tolk_check <path to Tolk.dll> [text]\n");
    return 2;
  }
  char dir[MAX_PATH];
  strncpy(dir, argv[1], sizeof dir - 1);
  dir[sizeof dir - 1] = 0;
  char *slash = strrchr(dir, '\\');
  if (slash != NULL) {
    *slash = 0;
    SetDllDirectoryA(dir);
  }
  HMODULE tolk = LoadLibraryA(argv[1]);
  if (tolk == NULL) {
    printf("FAIL load %s: error %lu\n", argv[1], GetLastError());
    return 1;
  }
  load_t load = (load_t)(void *)GetProcAddress(tolk, "Tolk_Load");
  try_sapi_t try_sapi = (try_sapi_t)(void *)GetProcAddress(tolk, "Tolk_TrySAPI");
  detect_t detect = (detect_t)(void *)GetProcAddress(tolk, "Tolk_DetectScreenReader");
  output_t output = (output_t)(void *)GetProcAddress(tolk, "Tolk_Output");
  if (!load || !try_sapi || !detect || !output) {
    printf("FAIL missing a Tolk export\n");
    return 1;
  }
  try_sapi(true);
  load();
  const wchar_t *first = detect();
  bool first_ok = output(L"Tolk check, right after loading", false);
  Sleep(1000);
  const wchar_t *later = detect();
  wchar_t text[1024] = L"Tolk check, a second later";
  wchar_t given[1024];
  if (argc > 2 && MultiByteToWideChar(CP_UTF8, 0, argv[2], -1, given, 1024) > 0) wcscpy(text, given);
  bool later_ok = output(text, false);
  bool ok = later != NULL && wcscmp(later, L"NVDA") == 0 && later_ok;
  printf("%s at load: %ls (output %d); a second later: %ls (output %d)\n", ok ? "OK" : "FAIL",
         first ? first : L"none", first_ok, later ? later : L"none", later_ok);
  Sleep(3000);
  return ok ? 0 : 1;
}
