// KakarotAccess-Launcher.exe entry point.
//
//   KakarotAccess-Launcher.exe                 verify, lease the Reloaded pointer, start and inject
//                                              the ORIGINAL build (default route)
//   KakarotAccess-Launcher.exe --hd            the same for the HD build under dlc\Remaster
//   KakarotAccess-Launcher.exe --steam <AT.exe>  route by the command Steam expanded from %command%:
//                                              the original AT.exe or dlc\Remaster\AT.exe, each
//                                              matched by canonical path AND pinned hash/size
//   KakarotAccess-Launcher.exe --verify        run every preflight check only; changes nothing
//   KakarotAccess-Launcher.exe --bind <game folder>  bind the package to this machine's game folder
//                                              (the installer runs it after extracting a release)
//   --no-update-check                          skip the release check before launching
//   KakarotAccess-Launcher.exe --describe-contract   print the compiled contract as JSON
//   --quiet                                    never show a message box (logs only)
//
// Test builds (KA_LAUNCHER_TEST_BUILD, never packaged) also accept --test-pointer <file>, which is
// REQUIRED there for launches so tests can never touch the real %APPDATA% Reloaded pointer, and
// --test-skip-steam.
#include "launcher_core.h"
#include "launcher_update.h"

#include <shellapi.h>

#include <set>

using namespace kakarot;

namespace {

struct Options {
    bool verifyOnly = false;
    bool describe = false;
    bool quiet = false;
    bool hd = false;
    bool noUpdateCheck = false;
    fs::path bindRoot;
    fs::path steamCommand;
    bool steamCommandUnquoted = false;
    fs::path testPointer;
    bool testSkipSteam = false;
};

bool ParseOptions(const std::vector<std::wstring>& arguments, Options& options, std::wstring& error) {
    std::set<std::wstring> seen;
    for (size_t index = 0; index < arguments.size(); ++index) {
        const std::wstring& option = arguments[index];
        if (!seen.insert(option).second) {
            error = L"Duplicate option: " + option;
            return false;
        }
        if (option == L"--verify") options.verifyOnly = true;
        else if (option == L"--describe-contract") options.describe = true;
        else if (option == L"--quiet") options.quiet = true;
        else if (option == L"--hd") options.hd = true;
        else if (option == L"--no-update-check") options.noUpdateCheck = true;
        else if (option == L"--bind") {
            if (index + 1 >= arguments.size() || !fs::path(arguments[index + 1]).is_absolute()) {
                error = L"--bind needs the absolute path of the game folder after it.";
                return false;
            }
            options.bindRoot = arguments[++index];
        }
        else if (option == L"--steam") {
            // Everything after --steam is Steam's expansion of %command%: exactly one value, the
            // wrapper path (Steam quotes it). Several values are accepted only when they are one
            // unquoted path that exists; real extra launch arguments are new information and are
            // refused (and logged in full) rather than forwarded to the game blindly.
            if (index + 1 >= arguments.size()) {
                error = L"--steam needs the game's launch command after it (Steam supplies it as %command%).";
                return false;
            }
            std::wstring joined;
            for (size_t rest = index + 1; rest < arguments.size(); ++rest) {
                if (rest > index + 1) joined += L' ';
                joined += arguments[rest];
            }
            const size_t values = arguments.size() - index - 1;
            std::error_code probe;
            if (values > 1 && !fs::is_regular_file(fs::path(joined), probe)) {
                error = L"--steam received " + std::to_wstring(values) +
                        L" arguments instead of one launch command; extra Steam launch arguments are not "
                        L"forwarded: " + joined;
                return false;
            }
            options.steamCommand = joined;
            options.steamCommandUnquoted = values > 1;
            index = arguments.size() - 1;
            if (options.steamCommand.empty() || options.steamCommand == L"%command%" ||
                !options.steamCommand.is_absolute()) {
                error = L"Steam did not supply the game's launch command (expected an absolute path to AT.exe).";
                return false;
            }
        }
#ifdef KA_LAUNCHER_TEST_BUILD
        else if (option == L"--test-skip-steam") options.testSkipSteam = true;
        else if (option == L"--test-pointer" && index + 1 < arguments.size()) {
            options.testPointer = arguments[++index];
            if (!options.testPointer.is_absolute()) {
                error = L"--test-pointer must be an absolute path";
                return false;
            }
        }
#endif
        else {
            error = L"Unknown option: " + option;
            return false;
        }
    }
    if (options.verifyOnly && options.describe) {
        error = L"--verify and --describe-contract are exclusive";
        return false;
    }
    if (!options.bindRoot.empty() && (options.verifyOnly || options.describe || options.hd || !options.steamCommand.empty())) {
        error = L"--bind is used on its own";
        return false;
    }
    if (options.hd && !options.steamCommand.empty()) {
        error = L"--hd and --steam are exclusive: Steam's command already selects the build";
        return false;
    }
    return true;
}

#ifdef KA_LAUNCHER_TEST_BUILD
constexpr bool kTestBuild = true;
#else
constexpr bool kTestBuild = false;
#endif

void WriteStdout(const std::string& text) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == nullptr || out == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

std::string DescribeContract() {
    using namespace contract;
    auto q = [](const std::wstring& value) { return L"\"" + JsonEscape(value) + L"\""; };
    std::wstring json = L"{\n";
    json += L"  \"schemaVersion\": 1,\n";
    json += L"  \"testBuild\": " + std::wstring(kTestBuild ? L"true" : L"false") + L",\n";
    json += L"  \"nativeReader\": true,\n";
    json += L"  \"modId\": " + q(kModId) + L",\n";
    json += L"  \"modDirectory\": " + q(kModDirectory) + L",\n";
    json += L"  \"nativeDll64\": " + q(kNativeDll64) + L",\n";
    json += L"  \"hostAppId\": " + q(kHostAppId) + L",\n";
    json += L"  \"hostExecutableName\": " + q(kHostExecutableName) + L",\n";
    json += L"  \"hostSha256\": " + q(kHostSha256) + L",\n";
    json += L"  \"hostSize\": " + std::to_wstring(kHostSize) + L",\n";
    json += L"  \"hostEngine\": " + q(kHostEngine) + L",\n";
    json += L"  \"hostWrapper\": " + q(kHostBootstrapLauncher) + L",\n";
    json += L"  \"hostWrapperSha256\": " + q(kHostBootstrapLauncherSha256) + L",\n";
    json += L"  \"hostWrapperSize\": " + std::to_wstring(kHostBootstrapLauncherSize) + L",\n";
    json += L"  \"launchArguments\": " + q(kHostLaunchArguments) + L",\n";
    json += L"  \"routeVariable\": " + q(kRouteVariable) + L",\n";
    json += L"  \"hd\": {\n";
    json += L"    \"appsDirectory\": " + q(kHdAppsDirectory) + L",\n";
    json += L"    \"rootRelativeToGameRoot\": " + q(kHdRootRelative) + L",\n";
    json += L"    \"wrapper\": " + q(kHdBootstrapLauncher) + L",\n";
    json += L"    \"wrapperSha256\": " + q(kHdBootstrapLauncherSha256) + L",\n";
    json += L"    \"wrapperSize\": " + std::to_wstring(kHdBootstrapLauncherSize) + L",\n";
    json += L"    \"executable\": " + q(kHdExecutable) + L",\n";
    json += L"    \"sha256\": " + q(kHdSha256) + L",\n";
    json += L"    \"size\": " + std::to_wstring(kHdSize) + L",\n";
    json += L"    \"engine\": " + q(kHdEngine) + L",\n";
    json += L"    \"launchArguments\": " + q(kHdLaunchArguments) + L",\n";
    json += L"    \"workingDirectory\": " + q(kHdWorkingDirectory) + L"\n";
    json += L"  },\n";
    json += L"  \"steamAppId\": " + std::to_wstring(kSteamAppId) + L",\n";
    json += L"  \"reloadedVersion\": " + q(kReloadedVersion) + L",\n";
    json += L"  \"sharedHooksVersion\": " + q(kSharedHooksVersion) + L",\n";
    json += L"  \"dotnetVersion\": " + q(kDotnetVersion) + L",\n";
    json += L"  \"loaderFiles\": [";
    bool first = true;
    for (const auto& loader : kLoaderFiles) {
        json += first ? L"\n" : L",\n";
        first = false;
        json += L"    { \"path\": " + q(loader.path) + L", \"size\": " + std::to_wstring(loader.size) +
                L", \"sha256\": " + q(loader.sha256) + L" }";
    }
    json += L"\n  ]\n}\n";
    return WideToUtf8(json);
}

// A game update makes the pinned build unknown. Let the player keep playing,
// without accessibility, until a matching KakarotAccess release exists.
ExitCode OfferUnmoddedLaunch(const HostProfile& profile, Logger& log, std::wstring& userMessage) {
    const std::wstring question =
        L"DRAGON BALL Z: KAKAROT was updated, and this version of KakarotAccess does not support the new "
        L"game version yet.\n\nStart the game without accessibility?";
    const int answer = MessageBoxW(nullptr, question.c_str(), L"KakarotAccess",
                                   MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND);
    if (answer != IDYES) {
        log.W(L"The player declined to start the updated game without accessibility.");
        userMessage.clear();
        return ExitCode::UnsupportedHost;
    }
    if (!LaunchWithoutAccessibility(profile, log)) {
        userMessage = L"The game could not be started.";
        return ExitCode::TargetUnavailable;
    }
    return ExitCode::Success;
}

ExitCode Run(const Options& options, const fs::path& root, Logger& log, std::wstring& userMessage) {
    PayloadManifest manifest;
    std::wstring error;
    if (!options.bindRoot.empty()) {
        if (!BindPackage(root, options.bindRoot, log, error)) {
            log.W(L"Bind failed: " + error);
            userMessage = L"KakarotAccess could not be set up for this game folder:\n" + error;
            return ExitCode::MissingPayload;
        }
        return ExitCode::Success;
    }
    // A package extracted by hand, or a Steam library that moved: Steam's command names the game
    // folder, so follow it rather than refusing the launch.
    if (!options.steamCommand.empty() && LoadPayloadManifest(root, manifest, error)) {
        const fs::path steamRoot = GameRootFromSteamCommand(options.steamCommand);
        if (!steamRoot.empty() && !CanonicalPathsEqual(steamRoot, BoundGameRoot(manifest))) {
            log.W(L"Steam names another game folder (" + steamRoot.wstring() + L"); rebinding the package");
            if (!BindPackage(root, steamRoot, log, error)) log.W(L"Rebind failed: " + error);
        }
    }
    if (!LoadPayloadManifest(root, manifest, error) || !VerifyPayload(root, manifest, log, error)) {
        log.W(L"Payload rejected: " + error);
        userMessage = L"The KakarotAccess package is incomplete or modified:\n" + error +
                      L"\n\nExtract the package again.";
        return ExitCode::MissingPayload;
    }
    log.W(L"Bound original executable: " + manifest.hostPath.wstring());

    if (!options.verifyOnly && !options.quiet && !options.noUpdateCheck && !kTestBuild &&
        OfferUpdate(manifest.packageVersion, BoundGameRoot(manifest), log)) {
        return ExitCode::Success;
    }

    // The HD binding the packager recorded must be the one this launcher derives, or the package's
    // profiles (Apps-HD\...\AppConfig.json) would describe a different executable than we start.
    const HostProfile hdProfile = ResolveHostProfile(Route::Hd, manifest.hostPath);
    if (!manifest.hostHdPath.empty() &&
        !EqualsIgnoreCase(manifest.hostHdPath.lexically_normal().wstring(), hdProfile.executable.wstring())) {
        log.W(L"Payload HD binding " + manifest.hostHdPath.wstring() + L" differs from the derived " +
              hdProfile.executable.wstring());
        userMessage = L"The KakarotAccess package binds the HD build to an unexpected location:\n" +
                      manifest.hostHdPath.wstring() + L"\n\nExtract the package again.";
        return ExitCode::MissingPayload;
    }

    Route route = options.hd ? Route::Hd : Route::Original;
    if (!options.steamCommand.empty()) {
        log.W(L"Steam command: " + options.steamCommand.wstring() +
              (options.steamCommandUnquoted ? L" (arrived as several unquoted arguments; check the Launch Options quoting)"
                                            : L""));
        if (!RouteSteamCommand(options.steamCommand, manifest.hostPath, route, log, userMessage)) {
            return ExitCode::UnsupportedHost;
        }
    } else {
        log.W(options.hd ? L"Route selected by --hd" : L"Default route (original build)");
    }
    const HostProfile profile = ResolveHostProfile(route, manifest.hostPath);
    const HostProfile other = ResolveHostProfile(route == Route::Hd ? Route::Original : Route::Hd,
                                                manifest.hostPath);

    HostIdentity host;
    HANDLE hostLock = INVALID_HANDLE_VALUE;
    ExitCode hostResult = ValidateHost(profile, host, hostLock, log, userMessage);
    if (hostResult != ExitCode::Success) {
        log.W(L"Host rejected: " + std::wstring(ExitCodeName(hostResult)) + L": " + userMessage);
        if (hostResult == ExitCode::UnsupportedHost && host.unknownBuild && !options.quiet && !options.verifyOnly)
            return OfferUnmoddedLaunch(profile, log, userMessage);
        return hostResult;
    }
    struct LockGuard {
        HANDLE& handle;
        ~LockGuard() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } lockGuard{hostLock};

    std::wstring finding;
    if (DetectLegacyLoader(profile.executable.parent_path(), finding)) {
        log.W(L"Legacy loader present: " + finding);
        userMessage = L"The UE4SS version of KakarotAccess is still installed for this game (" + finding +
                      L").\nThe Reloaded build will not start beside it, because both would load into "
                      L"the game at once.";
        return ExitCode::LegacyLoaderPresent;
    }
    log.W(L"No legacy UE4SS proxy beside the game executable");

    if (!options.testSkipSteam) {
        std::wstring steam;
        bool running = IsSteamRunning(steam);
        log.W(steam);
        if (!running) {
            userMessage = L"Steam is not running. Start Steam and sign in, then run KakarotAccess again.";
            return ExitCode::SteamUnavailable;
        }
    }

    // Both editions are one Steam app: neither may be running when we start the selected one.
    DWORD runningPid = 0;
    if (IsHostAlreadyRunning(profile.executable, runningPid) ||
        IsHostAlreadyRunning(other.executable, runningPid)) {
        log.W(L"Game already running as process " + std::to_wstring(runningPid));
        userMessage = L"DRAGON BALL Z: KAKAROT is already running. Close it, then start it again "
                      L"from KakarotAccess.";
        return ExitCode::AlreadyRunning;
    }

    LaunchPlan plan;
    plan.host = host;
    plan.packageRoot = root;
    plan.runtimeRoot = root / contract::kRuntimeDirectory;
    plan.bootstrapper = root / contract::kReloadedDirectory / L"Loader" / L"X64" / L"Bootstrapper" /
                        L"Reloaded.Mod.Loader.Bootstrapper.dll";
    plan.otherEdition = other.executable;

    if (options.verifyOnly) {
        log.W(L"Preflight passed for the " + profile.label + L" route; --verify stops before any change");
        return ExitCode::Success;
    }

    fs::path pointer = DefaultReloadedPointerPath();
    if (kTestBuild) {
        if (options.testPointer.empty()) {
            userMessage = L"Test builds require --test-pointer for launches.";
            return ExitCode::InvalidArguments;
        }
        pointer = options.testPointer;
    }
    ReloadedPointerLease lease(root / contract::kReloadedDirectory, profile.appsDirectory, pointer, log);
    if (!lease.Ready()) {
        userMessage = L"Reloaded could not be prepared: " + lease.Diagnostic();
        return ExitCode::PointerLeaseUnavailable;
    }
    HANDLE handedOver = hostLock;
    hostLock = INVALID_HANDLE_VALUE;   // LaunchAndInject owns it now
    return LaunchAndInject(plan, handedOver, lease, log, userMessage);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    int count = 0;
    LPWSTR* raw = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::wstring> arguments;
    if (raw) {
        for (int index = 1; index < count; ++index) arguments.emplace_back(raw[index]);
        LocalFree(raw);
    }
    Options options;
    std::wstring parseError;
    bool parsed = raw && ParseOptions(arguments, options, parseError);

    if (parsed && options.describe) {
        WriteStdout(DescribeContract());
        return static_cast<int>(ExitCode::Success);
    }

    const fs::path root = SelfPath().parent_path();
    Logger log;
    log.Open(root / contract::kLogsDirectory, L"launcher.log");
    log.W(L"=== KakarotAccess Reloaded launcher (" + std::wstring(kTestBuild ? L"TEST build" : L"release") +
          L", Reloaded " + contract::kReloadedVersion + L", .NET " + contract::kDotnetVersion + L") ===");
    log.W(L"Command line: " + std::wstring(GetCommandLineW()));
    std::vector<wchar_t> cwd(32768);
    if (GetCurrentDirectoryW(static_cast<DWORD>(cwd.size()), cwd.data())) {
        // Under Steam this is the working directory Steam chose for the launch option.
        log.W(L"Working directory: " + std::wstring(cwd.data()));
    }
    log.W(L"Package root: " + root.wstring());

    ExitCode result;
    std::wstring userMessage;
    if (!parsed) {
        log.W(L"Argument error: " + parseError);
        userMessage = parseError;
        result = ExitCode::InvalidArguments;
    } else {
        try {
            result = Run(options, root, log, userMessage);
        } catch (const std::exception& exception) {
            log.W(L"Unexpected error: " + Utf8ToWide(exception.what()));
            userMessage = L"Unexpected launcher error.";
            result = ExitCode::InternalError;
        }
    }
    log.W(L"Exit " + std::to_wstring(static_cast<int>(result)) + L" (" + ExitCodeName(result) + L")");
    if (result != ExitCode::Success && !options.quiet && !userMessage.empty()) {
        std::wstring text = userMessage + L"\n\nLog: " + log.Path().wstring();
        MessageBoxW(nullptr, text.c_str(), L"KakarotAccess", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    }
    log.Close();
    return static_cast<int>(result);
}
