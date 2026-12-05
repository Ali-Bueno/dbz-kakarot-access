/* Test fixture: an x64 bootstrapper whose DllMain refuses to load, so the remote LoadLibraryW
   fails. The launcher must then terminate the target instead of leaving it running without speech. */
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    return reason == DLL_PROCESS_ATTACH ? FALSE : TRUE;
}
