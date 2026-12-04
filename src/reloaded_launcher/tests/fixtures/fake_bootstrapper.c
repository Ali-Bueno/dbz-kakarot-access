/* Test fixture: replaces Reloaded.Mod.Loader.Bootstrapper.dll inside a disposable test package.
   When injected it records what the real bootstrapper would see from inside the target process:
   image path, command line, working directory, the .NET/Steam environment the launcher provided
   and a copy of the leased Reloaded pointer (KA_FIXTURE_POINTER). Output: KA_FIXTURE_MARKER
   (UTF-8 key=value lines) plus <marker>.pointer. Written to a temporary name and renamed. */
#include <windows.h>

static void AppendLine(wchar_t* text, size_t capacity, const wchar_t* key, const wchar_t* value) {
    wcscat_s(text, capacity, key);
    wcscat_s(text, capacity, L"=");
    wcscat_s(text, capacity, value);
    wcscat_s(text, capacity, L"\n");
}

static void AppendEnvironment(wchar_t* text, size_t capacity, const wchar_t* name) {
    wchar_t value[4096];
    DWORD length = GetEnvironmentVariableW(name, value, 4096);
    AppendLine(text, capacity, name, length > 0 && length < 4096 ? value : L"<unset>");
}

static DWORD WINAPI Record(LPVOID unused) {
    static wchar_t text[65536];
    wchar_t marker[4096], temporary[4200], pointer[4096], pointerCopy[4200], buffer[4096];
    char utf8[196608];
    (void)unused;
    if (GetEnvironmentVariableW(L"KA_FIXTURE_MARKER", marker, 4096) == 0) return 0;
    text[0] = 0;
    GetModuleFileNameW(NULL, buffer, 4096);
    AppendLine(text, 65536, L"process", buffer);
    AppendLine(text, 65536, L"commandLine", GetCommandLineW());
    GetCurrentDirectoryW(4096, buffer);
    AppendLine(text, 65536, L"cwd", buffer);
    AppendEnvironment(text, 65536, L"DOTNET_ROOT");
    AppendEnvironment(text, 65536, L"DOTNET_ROOT_X64");
    AppendEnvironment(text, 65536, L"SteamAppId");
    AppendEnvironment(text, 65536, L"SteamGameId");
    AppendEnvironment(text, 65536, L"KAKAROT_ACCESS_HOST");
    if (GetEnvironmentVariableW(L"KA_FIXTURE_POINTER", pointer, 4096) > 0) {
        wcscpy_s(pointerCopy, 4200, marker);
        wcscat_s(pointerCopy, 4200, L".pointer");
        AppendLine(text, 65536, L"pointerCopied", CopyFileW(pointer, pointerCopy, FALSE) ? L"yes" : L"no");
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, (int)sizeof(utf8), NULL, NULL);
    wcscpy_s(temporary, 4200, marker);
    wcscat_s(temporary, 4200, L".tmp");
    HANDLE file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD written = 0;
    if (bytes > 1) WriteFile(file, utf8, (DWORD)(bytes - 1), &written, NULL);
    CloseHandle(file);
    MoveFileExW(temporary, marker, MOVEFILE_REPLACE_EXISTING);
    if (GetEnvironmentVariableW(L"KA_FIXTURE_WRITE_APPID", buffer, 4096) > 0) {
        DWORD length = GetModuleFileNameW(NULL, buffer, 4096);
        while (length > 0 && buffer[length - 1] != L'\\') --length;
        wcscpy_s(buffer + length, 4096 - length, L"steam_appid.txt");
        file = CreateFileW(buffer, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            WriteFile(file, "851850", 6, &written, NULL);
            CloseHandle(file);
        }
    }
    if (GetEnvironmentVariableW(L"KA_FIXTURE_SKIP_READY", buffer, 4096) == 0 &&
        GetEnvironmentVariableW(L"KAKAROT_ACCESS_READY_EVENT", buffer, 4096) > 0) {
        HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, buffer);
        if (event) {
            SetEvent(event);
            CloseHandle(event);
        }
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(NULL, 0, Record, NULL, 0, NULL);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
