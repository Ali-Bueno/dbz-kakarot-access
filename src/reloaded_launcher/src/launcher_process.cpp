#include "launcher_core.h"
#include "../../reloaded_native/launch_protocol.h"

#include <objbase.h>
#include <string_view>
#include <tlhelp32.h>

namespace kakarot {

// ---- scoped environment ----------------------------------------------------------------------------

ScopedEnvironment::~ScopedEnvironment() {
    for (auto it = prior_.rbegin(); it != prior_.rend(); ++it) {
        SetEnvironmentVariableW(it->name.c_str(), it->existed ? it->value.c_str() : nullptr);
    }
}

bool ScopedEnvironment::Set(const wchar_t* name, const std::wstring& value) {
    Prior prior{name, L"", false};
    DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
    if (required > 0) {
        std::vector<wchar_t> buffer(required);
        DWORD copied = GetEnvironmentVariableW(name, buffer.data(), required);
        if (copied < required) {
            prior.existed = true;
            prior.value.assign(buffer.data(), copied);
        }
    }
    if (!SetEnvironmentVariableW(name, value.c_str())) return false;
    prior_.push_back(std::move(prior));
    return true;
}

// ---- remote module discovery and injection ---------------------------------------------------------

namespace {

struct ScopedHandle {
    HANDLE value;
    ~ScopedHandle() { Close(); }
    void Close() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = nullptr;
    }
};

// Reloaded's Steam hook writes this file in the executable directory. Refuse
// a pre-existing file and remove only the exact marker created during this run.
class SteamAppIdMarker {
public:
    SteamAppIdMarker(const fs::path& executable, Logger& log)
        : path_(executable.parent_path() / L"steam_appid.txt"), log_(log) {}

    bool Arm() {
        if (GetFileAttributesW(path_.c_str()) != INVALID_FILE_ATTRIBUTES ||
            GetLastError() != ERROR_FILE_NOT_FOUND) return false;
        GetSystemTimeAsFileTime(&started_);
        armed_ = true;
        return true;
    }

    bool Clear() const {
        if (!armed_) return true;
        ScopedHandle file{CreateFileW(path_.c_str(), GENERIC_READ | DELETE, 0, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
        if (file.value == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
        BY_HANDLE_FILE_INFORMATION info{};
        char bytes[7]{};
        DWORD size = 0;
        if (!GetFileInformationByHandle(file.value, &info) || info.nNumberOfLinks != 1 ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
            CompareFileTime(&info.ftCreationTime, &started_) < 0 ||
            !ReadFile(file.value, bytes, sizeof bytes, &size, nullptr) ||
            std::string_view(bytes, size) != std::to_string(contract::kSteamAppId)) {
            log_.W(L"Preserving a Steam AppID file that does not match this launch.");
            return false;
        }
        FILE_DISPOSITION_INFO remove{TRUE};
        if (!SetFileInformationByHandle(file.value, FileDispositionInfo, &remove, sizeof remove)) {
            log_.Err(L"Clear temporary Steam AppID marker", GetLastError());
            return false;
        }
        file.Close();
        log_.W(L"Removed the temporary Steam AppID marker created by Reloaded.");
        return true;
    }

    ~SteamAppIdMarker() { Clear(); }

private:
    fs::path path_;
    Logger& log_;
    FILETIME started_{};
    bool armed_{};
};

LPVOID WaitForRemoteModuleBase(HANDLE process, DWORD processId, const std::wstring& moduleName,
                               DWORD timeoutMilliseconds, Logger& log) {
    const ULONGLONG started = GetTickCount64();
    DWORD lastError = ERROR_SUCCESS;
    for (unsigned attempts = 1;; ++attempts) {
        DWORD state = WaitForSingleObject(process, 0);
        if (state != WAIT_TIMEOUT) {
            log.W(L"Target exited while waiting for module " + moduleName);
            return nullptr;
        }
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, processId);
        if (snapshot == INVALID_HANDLE_VALUE) {
            lastError = GetLastError();
            if (lastError != ERROR_BAD_LENGTH && lastError != ERROR_PARTIAL_COPY) {
                log.Err(L"CreateToolhelp32Snapshot(modules)", lastError);
                return nullptr;
            }
        } else {
            MODULEENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            LPVOID base = nullptr;
            for (BOOL more = Module32FirstW(snapshot, &entry); more; more = Module32NextW(snapshot, &entry)) {
                if (_wcsicmp(entry.szModule, moduleName.c_str()) == 0) {
                    base = entry.modBaseAddr;
                    break;
                }
            }
            CloseHandle(snapshot);
            if (base) return base;
        }
        ULONGLONG elapsed = GetTickCount64() - started;
        if (elapsed >= timeoutMilliseconds) {
            log.W(L"Timed out waiting for module " + moduleName + L" after " +
                  std::to_wstring(attempts) + L" attempts (" + std::to_wstring(elapsed) + L" ms)");
            return nullptr;
        }
        Sleep(10);
    }
}

LPTHREAD_START_ROUTINE ResolveRemoteLoadLibraryW(HANDLE process, DWORD processId, Logger& log) {
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    FARPROC loadLibrary = kernel32 ? GetProcAddress(kernel32, "LoadLibraryW") : nullptr;
    if (!loadLibrary) {
        log.Err(L"GetProcAddress(LoadLibraryW)", GetLastError());
        return nullptr;
    }
    LPVOID remoteBase = WaitForRemoteModuleBase(process, processId, L"kernel32.dll", 10000, log);
    if (!remoteBase) return nullptr;
    uintptr_t offset = reinterpret_cast<uintptr_t>(loadLibrary) - reinterpret_cast<uintptr_t>(kernel32);
    return reinterpret_cast<LPTHREAD_START_ROUTINE>(reinterpret_cast<uintptr_t>(remoteBase) + offset);
}

bool InjectBootstrapper(HANDLE process, DWORD processId, const fs::path& dll, Logger& log) {
    const std::wstring path = dll.wstring();
    const size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    LPVOID remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        log.Err(L"VirtualAllocEx", GetLastError());
        return false;
    }
    if (!WriteProcessMemory(process, remote, path.c_str(), bytes, nullptr)) {
        log.Err(L"WriteProcessMemory", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    LPTHREAD_START_ROUTINE loadLibrary = ResolveRemoteLoadLibraryW(process, processId, log);
    if (!loadLibrary) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    HANDLE thread = CreateRemoteThread(process, nullptr, 0, loadLibrary, remote, 0, nullptr);
    if (!thread) {
        log.Err(L"CreateRemoteThread", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return false;
    }
    DWORD wait = WaitForSingleObject(thread, 30000);
    DWORD exitCode = 0;
    bool exited = wait == WAIT_OBJECT_0 && GetExitCodeThread(thread, &exitCode);
    CloseHandle(thread);
    if (wait != WAIT_OBJECT_0) {
        // Leave the path allocated: the remote LoadLibraryW may still be reading it.
        log.W(L"Remote LoadLibraryW did not finish within 30 s");
        return false;
    }
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    // The thread exit code is only the low 32 bits of the HMODULE, so confirm via the module list.
    LPVOID loaded = WaitForRemoteModuleBase(process, processId, dll.filename().wstring(), 2000, log);
    if (!exited || !loaded) {
        log.W(L"Remote LoadLibraryW did not load the bootstrapper (thread exit " +
              std::to_wstring(exitCode) + L")");
        return false;
    }
    log.W(L"Injected the Reloaded bootstrapper");
    return true;
}

bool QueryProcessMachine(HANDLE process, uint16_t& machine) {
    using IsWow64Process2Fn = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
    auto isWow64Process2 = reinterpret_cast<IsWow64Process2Fn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"));
    if (isWow64Process2) {
        USHORT processMachine = IMAGE_FILE_MACHINE_UNKNOWN, nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;
        if (!isWow64Process2(process, &processMachine, &nativeMachine)) return false;
        machine = processMachine == IMAGE_FILE_MACHINE_UNKNOWN ? nativeMachine : processMachine;
        return true;
    }
    BOOL wow64 = FALSE;
    if (!IsWow64Process(process, &wow64)) return false;
    machine = wow64 ? IMAGE_FILE_MACHINE_I386 : IMAGE_FILE_MACHINE_AMD64;
    return true;
}

void Abandon(PROCESS_INFORMATION& process, ExitCode code, Logger& log) {
    log.W(L"Terminating the game process: " + std::wstring(ExitCodeName(code)));
    TerminateProcess(process.hProcess, static_cast<UINT>(code));
    WaitForSingleObject(process.hProcess, 5000);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

}  // namespace

ExitCode LaunchAndInject(const LaunchPlan& plan, HANDLE hostLock, ReloadedPointerLease& lease, Logger& log,
                         std::wstring& userMessage) {
    ScopedHandle imageLock{hostLock};
    SteamAppIdMarker steamMarker(plan.host.profile.executable, log);
    if (!steamMarker.Arm()) {
        userMessage = L"A steam_appid.txt file is already present or its status cannot be read. "
                      L"Reloaded could overwrite it, so KakarotAccess did not start the game.";
        return ExitCode::SteamAppIdConflict;
    }
    GUID token{};
    wchar_t tokenText[40]{};
    if (FAILED(CoCreateGuid(&token)) || !StringFromGUID2(token, tokenText, 40)) {
        userMessage = L"Could not create the native startup signal.";
        return ExitCode::NativeStartupFailed;
    }
    const auto readyName = std::wstring(launch_protocol::ready_prefix) + tokenText;
    SetLastError(ERROR_SUCCESS);
    ScopedHandle ready{CreateEventW(nullptr, TRUE, FALSE, readyName.c_str())};
    if (!ready.value || GetLastError() == ERROR_ALREADY_EXISTS) {
        log.Err(L"CreateEventW(native startup)", GetLastError());
        userMessage = L"Could not create the native startup signal.";
        return ExitCode::NativeStartupFailed;
    }
    // Mirror the route's AT.exe bootstrap: both Steam wrappers (original and dlc\Remaster) start their
    // shipping executable with the project argument "AT"; the working directory is the wrapper's own
    // folder. We start it directly (suspended) so the image can be verified first.
    const HostProfile& host = plan.host.profile;
    std::wstring command = L"\"" + host.executable.wstring() + L"\" " + host.launchArguments;
    std::vector<wchar_t> buffer(command.begin(), command.end());
    buffer.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    {
        ScopedEnvironment environment;
        const std::wstring runtime = plan.runtimeRoot.wstring();
        const std::wstring steamAppId = std::to_wstring(contract::kSteamAppId);
        const std::wstring routeName = RouteName(host.route);
        if (!environment.Set(L"DOTNET_ROOT_X64", runtime) || !environment.Set(L"DOTNET_ROOT", runtime) ||
            !environment.Set(L"SteamAppId", steamAppId) ||
            !environment.Set(L"SteamGameId", steamAppId) ||
            !environment.Set(contract::kRouteVariable, routeName) ||
            !environment.Set(launch_protocol::ready_variable, readyName)) {
            log.Err(L"SetEnvironmentVariableW", GetLastError());
            userMessage = L"The private .NET runtime could not be selected.";
            return ExitCode::RuntimeUnavailable;
        }
        log.W(L"Child environment: DOTNET_ROOT(_X64)=" + runtime + L"; SteamAppId/SteamGameId=" + steamAppId +
              L"; " + contract::kRouteVariable + L"=" + routeName + L"; native startup signal configured");
        log.W(L"CreateProcessW(suspended): " + command + L" in " + host.workingDirectory.wstring());
        if (!CreateProcessW(host.executable.c_str(), buffer.data(), nullptr, nullptr, FALSE,
                            CREATE_SUSPENDED, nullptr, host.workingDirectory.c_str(), &startup, &process)) {
            DWORD error = GetLastError();
            log.Err(L"CreateProcessW", error);
            userMessage = L"The game could not be started: " + Logger::FormatWin32Error(error);
            return ExitCode::TargetUnavailable;
        }
    }
    // The image is mapped now; the deny-write lock that covered hashing and creation can go.
    imageLock.Close();
    log.W(L"Game process " + std::to_wstring(process.dwProcessId) + L" created suspended");

    std::vector<wchar_t> image(32768);
    DWORD imageLength = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(process.hProcess, 0, image.data(), &imageLength) ||
        !CanonicalPathsEqual(fs::path(image.data(), image.data() + imageLength), host.executable)) {
        Abandon(process, ExitCode::TargetUnavailable, log);
        userMessage = L"The started process is not the verified game executable.";
        return ExitCode::TargetUnavailable;
    }
    uint16_t machine = 0;
    if (!QueryProcessMachine(process.hProcess, machine) || machine != IMAGE_FILE_MACHINE_AMD64) {
        Abandon(process, ExitCode::ArchitectureMismatch, log);
        userMessage = L"The started game process is not 64-bit.";
        return ExitCode::ArchitectureMismatch;
    }

    DWORD suspendCount = ResumeThread(process.hThread);
    if (suspendCount == static_cast<DWORD>(-1)) {
        log.Err(L"ResumeThread", GetLastError());
        Abandon(process, ExitCode::ResumeFailed, log);
        userMessage = L"The game process could not be resumed.";
        return ExitCode::ResumeFailed;
    }
    log.W(L"Resumed for loader initialization (prior suspend count " + std::to_wstring(suspendCount) + L")");
    const ULONGLONG resumedAt = GetTickCount64();

    if (!InjectBootstrapper(process.hProcess, process.dwProcessId, plan.bootstrapper, log)) {
        Abandon(process, ExitCode::InjectionFailed, log);
        userMessage = L"The accessibility loader could not be started, so the game was closed instead of "
                      L"running without speech.";
        return ExitCode::InjectionFailed;
    }

    // A slow first boot (shader compilation, a slow disk or speech backend) must
    // never close the player's game: after the grace period, warn and keep waiting.
    constexpr DWORD readerGraceMs = 45000;
    const HANDLE startupWait[] = { ready.value, process.hProcess };
    const DWORD boot = WaitForMultipleObjects(2, startupWait, FALSE, readerGraceMs);
    if (boot == WAIT_FAILED) {
        log.Err(L"WaitForMultipleObjects(native startup)", GetLastError());
        Abandon(process, ExitCode::NativeStartupFailed, log);
        userMessage = L"The native accessibility reader did not start. See Logs\\KakarotAccess.Reloaded.log.";
        return ExitCode::NativeStartupFailed;
    }
    bool nativeReady = false;
    const auto markReady = [&] {
        nativeReady = true;
        log.W(L"KakarotAccess native reader reported ready after " +
              std::to_wstring((GetTickCount64() - resumedAt) / 1000) + L" s");
        steamMarker.Clear();
        lease.Release();
    };
    if (boot == WAIT_OBJECT_0) {
        markReady();
    } else if (boot == WAIT_TIMEOUT) {
        log.W(L"The native reader is not ready after " + std::to_wstring(readerGraceMs / 1000) +
              L" s. The game keeps running; still waiting for the reader.");
        MessageBeep(MB_ICONWARNING);
    }

    for (unsigned heartbeat = 1;; ++heartbeat) {
        const DWORD wait = nativeReady ? WaitForSingleObject(process.hProcess, 60000)
                                       : WaitForMultipleObjects(2, startupWait, FALSE, 60000);
        if (!nativeReady && wait == WAIT_OBJECT_0) {
            markReady();
            continue;
        }
        if (wait == (nativeReady ? WAIT_OBJECT_0 : WAIT_OBJECT_0 + 1)) break;
        if (wait != WAIT_TIMEOUT) {
            log.Err(L"Wait(game)", GetLastError());
            break;
        }
        if (heartbeat % 10 == 0) log.W(L"Game still running (" + std::to_wstring(heartbeat) + L" min)");
    }
    DWORD gameExit = 0;
    GetExitCodeProcess(process.hProcess, &gameExit);
    const ULONGLONG ranFor = GetTickCount64() - resumedAt;
    log.W(L"Game exited with code " + std::to_wstring(gameExit) + L" after " + std::to_wstring(ranFor / 1000) + L" s");
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    // A DRM/Steam relaunch looks like an early exit followed by a fresh instance that we did not
    // start (and so carries no accessibility loader). Say so instead of leaving a silent game.
    if (ranFor < 60000) {
        for (int attempt = 0; attempt < 10; ++attempt) {
            DWORD other = 0;
            if (IsHostAlreadyRunning(host.executable, other) ||
                (!plan.otherEdition.empty() && IsHostAlreadyRunning(plan.otherEdition, other))) {
                log.W(L"The game was restarted outside the launcher as process " + std::to_wstring(other));
                userMessage = L"DRAGON BALL Z: KAKAROT was restarted outside KakarotAccess (for example by Steam), "
                              L"so the running game has no accessibility. Close the game and start it again from "
                              L"KakarotAccess-Launcher.exe.";
                return ExitCode::RelaunchedOutsideLauncher;
            }
            Sleep(500);
        }
    }
    if (!nativeReady) {
        userMessage = L"The game closed before the native accessibility reader became ready.";
        return ExitCode::NativeStartupFailed;
    }
    if (!steamMarker.Clear()) {
        userMessage = L"Could not safely clear Reloaded's temporary Steam AppID file. See Logs\\launcher.log.";
        return ExitCode::SteamAppIdConflict;
    }
    return ExitCode::Success;
}

}  // namespace kakarot
