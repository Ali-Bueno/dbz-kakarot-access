/* Test fixture: a disposable stand-in for AT-Win64-Shipping.exe (GUI subsystem, no window).
   KA_FIXTURE_HOLD_MS=<n>  stay alive n milliseconds, then exit 0 (used for "already running").
   KA_FIXTURE_MARKER=<f>   wait up to 15 s for the fake bootstrapper to write <f>, then exit 0;
                           exit 3 when it never appears (the launcher should have terminated us).
   KA_FIXTURE_RELAUNCH=1   after the marker appears, start a second copy of this executable (held
                           alive for 8 s) and exit at once: what a DRM/Steam relaunch looks like. */
#include <windows.h>
#include <stdlib.h>

static void RelaunchSelf(void) {
    wchar_t self[32768];
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    if (!GetModuleFileNameW(NULL, self, 32768)) return;
    SetEnvironmentVariableW(L"KA_FIXTURE_RELAUNCH", NULL);
    SetEnvironmentVariableW(L"KA_FIXTURE_HOLD_MS", L"8000");
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    if (CreateProcessW(self, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR commandLine, int show) {
    wchar_t value[32768];
    (void)instance;
    (void)previous;
    (void)commandLine;
    (void)show;
    if (GetEnvironmentVariableW(L"KA_FIXTURE_HOLD_MS", value, 32768) > 0) {
        Sleep((DWORD)_wtoi(value));
        return 0;
    }
    if (GetEnvironmentVariableW(L"KA_FIXTURE_MARKER", value, 32768) == 0) return 2;
    for (int attempt = 0; attempt < 300; ++attempt) {
        if (GetFileAttributesW(value) != INVALID_FILE_ATTRIBUTES) {
            if (GetEnvironmentVariableW(L"KA_FIXTURE_RELAUNCH", value, 32768) > 0) RelaunchSelf();
            return 0;
        }
        Sleep(50);
    }
    return 3;
}
