/* PE export fixture for the PRISM ABI check. The launcher tests never invoke it. */
#include <windows.h>

__declspec(dllexport) void prism_init(void) {}
__declspec(dllexport) void prism_shutdown(void) {}
__declspec(dllexport) void prism_registry_create_best(void) {}
__declspec(dllexport) void prism_backend_free(void) {}
__declspec(dllexport) void prism_backend_name(void) {}
__declspec(dllexport) void prism_backend_speak(void) {}
__declspec(dllexport) void prism_backend_stop(void) {}
__declspec(dllexport) void prism_backend_set_rate(void) {}
__declspec(dllexport) void prism_backend_set_volume(void) {}
__declspec(dllexport) void prism_backend_set_pitch(void) {}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reason;
    (void)reserved;
    return TRUE;
}
