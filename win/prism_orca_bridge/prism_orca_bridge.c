// prism_orca_bridge.dll: Prism's Orca Wine bridge, answered by the Sommelier helper on the Mac.
//
// Prism, running under Wine, loads prism_orca_bridge.dll and uses it as its Orca backend. Upstream's own
// bridge is a Winelib module that talks to Orca over D-Bus on Linux; this one is a plain Windows DLL that
// hands the text to the Sommelier client core (win/common), which sends it to the Mac helper.
//
// Where Prism looks for it (from Prism's source):
//   0.16.x to 0.18.2: a delay-load import. The ordinary DLL search (the exe's folder, the system folders,
//     the current folder, PATH) comes first; if that fails, the folder prism.dll was loaded from.
//   0.18.3 and later: an optional library. The folder prism.dll was loaded from comes first, then the
//     ordinary DLL search.
// So next to prism.dll always works (for Prism linked into another DLL, next to that DLL); next to the exe
// works too.
//
// The five exports match source/backends/raw/prism_orca_bridge.h, unchanged from Prism 0.16.6 to 0.18.4.
// Upstream calls the bridge API "intentionally unspecified", so recheck it when a mod moves to a new Prism.
#include "../common/sommelier_client.h"

#define BRIDGE_API __declspec(dllexport)

typedef struct PrismOrcaDBusInstance {
  int unused;
} PrismOrcaDBusInstance;

BRIDGE_API bool prism_orca_available(void) {
  return sml_installed();
}

BRIDGE_API bool prism_orca_create(PrismOrcaDBusInstance **out) {
  if (out == NULL) return false;
  *out = NULL;
  if (!sml_installed()) return false;
  PrismOrcaDBusInstance *h = (PrismOrcaDBusInstance *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *h);
  if (h == NULL) return false;
  *out = h;
  return true;
}

BRIDGE_API void prism_orca_destroy(PrismOrcaDBusInstance *h) {
  if (h != NULL) HeapFree(GetProcessHeap(), 0, h);
}

// Prism sends a stop first when its caller asked to interrupt.
BRIDGE_API bool prism_orca_speak(PrismOrcaDBusInstance *h, const char *text) {
  if (h == NULL || text == NULL) return false;
  return sml_speak_utf8(text, sml_strlen(text));
}

BRIDGE_API bool prism_orca_stop(PrismOrcaDBusInstance *h) {
  if (h == NULL) return false;
  return sml_stop();
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(inst);
    sml_attach();
  } else if (reason == DLL_PROCESS_DETACH) {
    sml_detach(reserved);
  }
  return TRUE;
}
