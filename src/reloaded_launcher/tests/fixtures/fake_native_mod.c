/* Test fixture: a minimal native Reloaded II mod. Exports the loader entry point and
   the package's native runtime marker. Never loaded into the real game. */
#include <windows.h>

__declspec(dllexport) void ReloadedStart(void) {}
#ifndef KA_FIXTURE_LEGACY_READER
__declspec(dllexport) unsigned KakarotAccessNativeRuntime(void) { return 1; }
#endif

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reason;
    (void)reserved;
    return TRUE;
}
