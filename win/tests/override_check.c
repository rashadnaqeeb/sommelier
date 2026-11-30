// override_check.exe <dll name>: load a DLL by bare name, as a mod loader's proxy is loaded, and print the file
// it came from. With a proxy of that name beside the exe, Wine loads its own builtin unless WINEDLLOVERRIDES
// (or the prefix's DllOverrides) says name=n,b; this shows which one won.
#include <stdio.h>
#include <windows.h>

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: override_check <dll name>\n");
    return 2;
  }
  HMODULE dll = LoadLibraryA(argv[1]);
  if (dll == NULL) {
    printf("FAIL load %s: error %lu\n", argv[1], GetLastError());
    return 1;
  }
  char path[MAX_PATH];
  GetModuleFileNameA(dll, path, sizeof path);
  printf("%s %s from %s\n", GetProcAddress(dll, "sommelier_test_proxy") ? "native" : "builtin", argv[1], path);
  return 0;
}
