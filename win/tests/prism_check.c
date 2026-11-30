// prism_check.exe [--expect <backend>] <path to prism.dll> [text]: load a mod's prism.dll the way a mod does,
// take Prism's best backend, and speak through it. Under Wine with Sommelier installed, the backend should be Orca
// (the forwarder) and the text should be heard on the Mac. Put the forwarder next to prism.dll, in a folder that
// is not the exe's, to check that Prism finds it there. --expect names another backend to count as right: NVDA
// for the Prism builds with no Orca backend, in a bottle with Sommelier's NVDA server, or SAPI.
//
// Uses only Prism calls whose signatures are the same from 0.16.6 to 0.18.4.
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

typedef void *(__cdecl *init_t)(void *config);
typedef void(__cdecl *shutdown_t)(void *ctx);
typedef void *(__cdecl *create_best_t)(void *ctx);
typedef const char *(__cdecl *name_t)(void *backend);
typedef int(__cdecl *speak_t)(void *backend, const char *text, bool interrupt);
typedef void(__cdecl *free_t)(void *backend);

int main(int argc, char **argv) {
  const char *expect = "Orca";
  if (argc > 2 && strcmp(argv[1], "--expect") == 0) {
    expect = argv[2];
    argv += 2;
    argc -= 2;
  }
  if (argc < 2) {
    fprintf(stderr, "usage: prism_check [--expect <backend>] <path to prism.dll> [text]\n");
    return 2;
  }
  const char *text = argc > 2 ? argv[2] : "Prism check";
  HMODULE prism = LoadLibraryA(argv[1]);
  if (prism == NULL) {
    printf("FAIL load %s: error %lu\n", argv[1], GetLastError());
    return 1;
  }
  init_t init = (init_t)(void *)GetProcAddress(prism, "prism_init");
  shutdown_t shutdown = (shutdown_t)(void *)GetProcAddress(prism, "prism_shutdown");
  create_best_t create_best = (create_best_t)(void *)GetProcAddress(prism, "prism_registry_create_best");
  name_t name = (name_t)(void *)GetProcAddress(prism, "prism_backend_name");
  speak_t speak = (speak_t)(void *)GetProcAddress(prism, "prism_backend_speak");
  free_t backend_free = (free_t)(void *)GetProcAddress(prism, "prism_backend_free");
  if (!init || !shutdown || !create_best || !name || !speak || !backend_free) {
    printf("FAIL %s lacks a Prism function this check uses\n", argv[1]);
    return 1;
  }
  void *ctx = init(NULL);
  if (ctx == NULL) {
    printf("FAIL prism_init\n");
    return 1;
  }
  void *backend = create_best(ctx);
  if (backend == NULL) {
    printf("FAIL no backend\n");
    shutdown(ctx);
    return 1;
  }
  const char *backend_name = name(backend);
  if (backend_name == NULL) backend_name = "(no name)";
  int err = speak(backend, text, false);
  HMODULE bridge = GetModuleHandleA("prism_orca_bridge.dll");
  char bridge_path[MAX_PATH] = "(not loaded)";
  if (bridge != NULL) GetModuleFileNameA(bridge, bridge_path, sizeof bridge_path);
  printf("%s backend=%s speak=%d bridge=%s\n", err == 0 && strcmp(backend_name, expect) == 0 ? "OK" : "FAIL",
         backend_name, err, bridge_path);
  Sleep(1500);  // let a queued line leave before the process goes
  backend_free(backend);
  shutdown(ctx);
  return 0;
}
