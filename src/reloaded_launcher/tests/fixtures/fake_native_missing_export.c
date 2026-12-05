/* Test fixture: a native DLL WITHOUT the Reloaded entry point. The package verifier must refuse it. */
#include <windows.h>

__declspec(dllexport) void ReloadedBegin(void) {}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reason;
    (void)reserved;
    return TRUE;
}
