// KakarotAccess Reloaded launcher: shared declarations.
//
// The launcher is the portable entry point for the Reloaded II build of KakarotAccess. It starts one
// of the two Steam x64 AT-Win64-Shipping.exe builds directly (the original, or the HD build under
// dlc\Remaster; never AT.exe, Steam settings, IFEO or a proxy DLL), injects Reloaded's official x64
// bootstrapper and leases the Reloaded pointer through startup. The route is the original by default,
// `--hd` for development, or the Steam launch wrapper Steam expanded from `%command%`. Everything it
// trusts is pinned in contract.json (compiled into contract.generated.h by build.ps1) or listed in
// the package's payload.sha256.
#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "contract.generated.h"

namespace kakarot {
namespace fs = std::filesystem;

enum class ExitCode : int {
    Success = 0,
    InvalidArguments = 10,
    UnsupportedHost = 11,
    MissingPayload = 12,
    PointerLeaseUnavailable = 13,
    TargetUnavailable = 14,
    ArchitectureMismatch = 15,
    InjectionFailed = 17,
    ResumeFailed = 18,
    RuntimeUnavailable = 19,
    LegacyLoaderPresent = 21,
    SteamUnavailable = 22,
    AlreadyRunning = 23,
    RelaunchedOutsideLauncher = 24,
    NativeStartupFailed = 25,
    SteamAppIdConflict = 26,
    InternalError = 30
};

const wchar_t* ExitCodeName(ExitCode code);

// ---- logging -----------------------------------------------------------------------------------

class Logger {
public:
    ~Logger() { Close(); }
    void Open(const fs::path& directory, const wchar_t* fileName);
    void Close();
    const fs::path& Path() const { return path_; }
    void W(const std::wstring& message);
    void Err(const std::wstring& where, DWORD error);
    static std::wstring FormatWin32Error(DWORD error);

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
    fs::path path_;
};

// ---- strings, files and hashes -----------------------------------------------------------------

std::wstring ToLower(std::wstring value);
bool EqualsIgnoreCase(const std::wstring& left, const std::wstring& right);
std::wstring Utf8ToWide(const std::string& value);
std::string WideToUtf8(const std::wstring& value);
std::wstring JsonEscape(const std::wstring& value);
fs::path SelfPath();
bool IsReparsePoint(const fs::path& path);
bool ReadFileBytes(const fs::path& path, std::string& content);
bool WriteUtf8FileAtomic(const fs::path& path, const std::string& content);
bool Sha256File(const fs::path& path, std::wstring& digest, uint64_t& size, std::wstring& error);
bool ReadPeMachine(const fs::path& path, uint16_t& machine, std::wstring& error);
bool CanonicalPathsEqual(const fs::path& left, const fs::path& right);

// ---- payload manifest ----------------------------------------------------------------------------

struct PayloadEntry {
    std::wstring relative;   // backslash-separated, relative to the package root
    uint64_t size = 0;
    std::wstring sha256;     // uppercase hex
    bool critical = false;   // hashed on every launch (others: presence + size)
};

struct PayloadManifest {
    std::wstring packageVersion;
    fs::path hostPath;      // the bound ORIGINAL shipping executable
    fs::path hostHdPath;    // optional: the HD shipping executable the packager derived from it
    std::vector<PayloadEntry> entries;
};

bool LoadPayloadManifest(const fs::path& root, PayloadManifest& manifest, std::wstring& error);
bool VerifyPayload(const fs::path& root, const PayloadManifest& manifest, Logger& log,
                   std::wstring& error);

// ---- routes, hosts, legacy loader, Steam ---------------------------------------------------------

// Which engine build this launch targets. Both are the same Steam app (851850) and both shipping
// executables share a file name; they differ by location, hash, engine version and launch wrapper.
enum class Route { Original, Hd };

const wchar_t* RouteName(Route route);           // "original" / "hd" (the child's KAKAROT_ACCESS_HOST)

// Everything the launcher knows about one route, derived from the bound original executable and the
// compiled contract. Nothing here has been checked against the disk yet.
struct HostProfile {
    Route route = Route::Original;
    std::wstring label;              // for messages
    fs::path executable;             // the shipping executable to start and hash
    fs::path gameRoot;               // the folder holding this route's AT.exe wrapper
    fs::path wrapper;                // that wrapper (what Steam's %command% expands to)
    std::wstring wrapperSha256;
    uint64_t wrapperSize = 0;
    std::wstring sha256;             // pinned shipping-executable identity
    uint64_t size = 0;
    std::wstring engine;
    std::wstring launchArguments;    // the wrapper's project argument ("AT")
    fs::path workingDirectory;       // where the shipping executable is started
    std::wstring appsDirectory;      // Reloaded profile directory leased for this route
};

HostProfile ResolveHostProfile(Route route, const fs::path& boundOriginalExecutable);

// The validated identity of the executable that will be started.
struct HostIdentity {
    HostProfile profile;
    std::wstring sha256;
    uint64_t size = 0;
    bool unknownBuild = false;       // set on rejection: a build no package knows, e.g. a game update
};

// Starts the route's Steam wrapper with no accessibility, for a game build this package predates.
bool LaunchWithoutAccessibility(const HostProfile& profile, Logger& log);

// Validates the route's executable by full path, PE machine and SHA-256. On success `lockHandle`
// holds a deny-write handle to the executable that the caller keeps until the process exists.
ExitCode ValidateHost(const HostProfile& profile, HostIdentity& identity, HANDLE& lockHandle,
                      Logger& log, std::wstring& userMessage);

// Steam launch routing: the command Steam expanded from %command% must be one of the two pinned
// wrappers (canonical path AND hash/size). Returns false with `userMessage` set otherwise.
bool RouteSteamCommand(const fs::path& steamCommand, const fs::path& boundOriginalExecutable,
                       Route& route, Logger& log, std::wstring& userMessage);

// True when a legacy proxy next to the game would load UE4SS into the process.
bool DetectLegacyLoader(const fs::path& executableDirectory, std::wstring& finding);

bool IsSteamRunning(std::wstring& diagnostic);
bool IsHostAlreadyRunning(const fs::path& executable, DWORD& processId);

// ---- Reloaded pointer lease ------------------------------------------------------------------------

// `appsDirectory` selects the profile directory Reloaded sees (ApplicationConfigDirectory). Each
// route has its own, so the loader can only ever resolve the profile of the executable we started:
// the pinned 1.30.3 Loader.FindThisApplication falls back from a path match to an AppId match, and
// both editions share the AppId "at-win64-shipping.exe".
std::string ReloadedPointerContent(const fs::path& reloadedRoot, const std::wstring& appsDirectory);
fs::path DefaultReloadedPointerPath();

class ReloadedPointerLease {
public:
    ReloadedPointerLease(const fs::path& reloadedRoot, const std::wstring& appsDirectory,
                         const fs::path& pointerPath, Logger& log, DWORD waitMilliseconds = 20000);
    ~ReloadedPointerLease();
    ReloadedPointerLease(const ReloadedPointerLease&) = delete;
    ReloadedPointerLease& operator=(const ReloadedPointerLease&) = delete;

    bool Ready() const { return ready_; }
    const std::wstring& Diagnostic() const { return diagnostic_; }
    void Release();

private:
    void Fail(const std::wstring& diagnostic);
    void RestoreAfterFailedWrite();

    fs::path pointer_;
    fs::path backup_;
    std::string content_;
    bool hadOriginal_ = false;
    bool ready_ = false;
    HANDLE mutex_ = nullptr;
    bool ownsMutex_ = false;
    Logger* log_ = nullptr;
    std::wstring diagnostic_;
};

// ---- process launch ------------------------------------------------------------------------------

class ScopedEnvironment {
public:
    ScopedEnvironment() = default;
    ~ScopedEnvironment();
    ScopedEnvironment(const ScopedEnvironment&) = delete;
    ScopedEnvironment& operator=(const ScopedEnvironment&) = delete;
    bool Set(const wchar_t* name, const std::wstring& value);

private:
    struct Prior { std::wstring name; std::wstring value; bool existed = false; };
    std::vector<Prior> prior_;
};

struct LaunchPlan {
    HostIdentity host;
    fs::path packageRoot;
    fs::path bootstrapper;
    fs::path runtimeRoot;
    fs::path otherEdition;    // the other route's executable: it must not be running either
};

// Takes ownership of `hostLock` (closed once the suspended process exists or creation fails).
// Releases the shared Reloaded profile once the native reader reports a successful startup.
ExitCode LaunchAndInject(const LaunchPlan& plan, HANDLE hostLock, ReloadedPointerLease& lease, Logger& log,
                         std::wstring& userMessage);

}  // namespace kakarot
