// A stand-in for a mod loader's proxy DLL (Doorstop's winhttp.dll, a proxy version.dll): copied under the
// system DLL's name for override_check.exe. It exports only a marker.
#include <windows.h>

__declspec(dllexport) int sommelier_test_proxy(void) { return 1; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}
