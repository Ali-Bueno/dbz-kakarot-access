#include "launcher_update.h"

#include <winhttp.h>

#include <cwctype>
#include <sstream>

namespace kakarot {
namespace {

// The release channel. /releases/latest answers with a redirect to the newest release's tag, which
// is all the check needs: no API call, so no API rate limit.
constexpr wchar_t kGithubHost[] = L"github.com";
constexpr wchar_t kLatestPath[] = L"/Ali-Bueno/dbz-kakarot-access/releases/latest";
constexpr wchar_t kInstallerPath[] =
    L"/Ali-Bueno/dbz-kakarot-access/releases/latest/download/KakarotAccessInstaller.exe";
constexpr DWORD kCheckTimeoutMs = 4000;
constexpr DWORD kDownloadTimeoutMs = 30000;

std::wstring Replace(std::wstring text, const std::wstring& from, const std::wstring& to, size_t& count) {
    count = 0;
    if (from.empty()) return text;
    for (size_t at = text.find(from); at != std::wstring::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
        ++count;
    }
    return text;
}

bool Spanish() {
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_SPANISH;
}

std::vector<std::wstring> SplitLines(const std::wstring& text) {
    std::vector<std::wstring> lines;
    std::wstringstream stream(text);
    std::wstring line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

struct Internet {
    HINTERNET session = nullptr;
    HINTERNET connection = nullptr;
    HINTERNET request = nullptr;
    ~Internet() {
        if (request) WinHttpCloseHandle(request);
        if (connection) WinHttpCloseHandle(connection);
        if (session) WinHttpCloseHandle(session);
    }
};

bool OpenRequest(Internet& net, const std::wstring& userAgent, const wchar_t* path, DWORD timeoutMs,
                 bool followRedirects, Logger& log) {
    net.session = WinHttpOpen(userAgent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!net.session) {
        log.Err(L"WinHttpOpen", GetLastError());
        return false;
    }
    WinHttpSetTimeouts(net.session, static_cast<int>(timeoutMs), static_cast<int>(timeoutMs),
                       static_cast<int>(timeoutMs), static_cast<int>(timeoutMs));
    net.connection = WinHttpConnect(net.session, kGithubHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!net.connection) {
        log.Err(L"WinHttpConnect", GetLastError());
        return false;
    }
    net.request = WinHttpOpenRequest(net.connection, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!net.request) {
        log.Err(L"WinHttpOpenRequest", GetLastError());
        return false;
    }
    if (!followRedirects) {
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(net.request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    }
    if (!WinHttpSendRequest(net.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(net.request, nullptr)) {
        log.Err(L"Update request", GetLastError());
        return false;
    }
    return true;
}

DWORD StatusCode(HINTERNET request) {
    DWORD status = 0;
    DWORD size = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    return status;
}

// The newest release's tag ("v0.2.1"), from the redirect of /releases/latest; empty on failure.
std::wstring LatestTag(const std::wstring& userAgent, Logger& log) {
    Internet net;
    if (!OpenRequest(net, userAgent, kLatestPath, kCheckTimeoutMs, false, log)) return {};
    const DWORD status = StatusCode(net.request);
    DWORD size = 0;
    WinHttpQueryHeaders(net.request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER,
                        &size, WINHTTP_NO_HEADER_INDEX);
    if (status < 300 || status >= 400 || size == 0) {
        log.W(L"Update check: GitHub answered " + std::to_wstring(status) + L" without a release redirect");
        return {};
    }
    std::wstring location(size / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(net.request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location.data(),
                             &size, WINHTTP_NO_HEADER_INDEX)) {
        return {};
    }
    location.resize(size / sizeof(wchar_t));
    const auto marker = location.rfind(L"/tag/");
    if (marker == std::wstring::npos) {
        log.W(L"Update check: unexpected redirect " + location);
        return {};
    }
    return location.substr(marker + 5);
}

bool Download(const std::wstring& userAgent, const wchar_t* path, const fs::path& target, Logger& log) {
    Internet net;
    if (!OpenRequest(net, userAgent, path, kDownloadTimeoutMs, true, log)) return false;
    const DWORD status = StatusCode(net.request);
    if (status != 200) {
        log.W(L"Installer download answered " + std::to_wstring(status));
        return false;
    }
    std::string body;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(net.request, &available)) {
            log.Err(L"Installer download", GetLastError());
            return false;
        }
        if (available == 0) break;
        const size_t offset = body.size();
        body.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(net.request, body.data() + offset, available, &read)) {
            log.Err(L"Installer download", GetLastError());
            return false;
        }
        body.resize(offset + read);
    }
    // A Windows program starts with "MZ"; anything else is an error page.
    if (body.size() < 4096 || body[0] != 'M' || body[1] != 'Z') {
        log.W(L"Installer download is not a program (" + std::to_wstring(body.size()) + L" bytes)");
        return false;
    }
    return WriteUtf8FileAtomic(target, body);
}

// A folder without its trailing separator (a drive root keeps it). Needed both to substitute paths
// consistently and to quote one on a command line, where `\"` would escape the closing quote.
fs::path WithoutTrailingSeparator(const fs::path& path) {
    std::wstring text = path.lexically_normal().wstring();
    while (text.size() > 3 && (text.back() == L'\\' || text.back() == L'/')) text.pop_back();
    return fs::path(text);
}

}  // namespace

fs::path GameRootFromSteamCommand(const fs::path& steamCommand) {
    if (!EqualsIgnoreCase(steamCommand.filename().wstring(), contract::kHostBootstrapLauncher)) return {};
    const fs::path folder = steamCommand.parent_path().lexically_normal();
    // dlc\Remaster\AT.exe belongs to the game folder two levels up.
    const fs::path hdRoot = fs::path(contract::kHdRootRelative).lexically_normal();
    fs::path probe = folder;
    std::vector<std::wstring> tail;
    for (auto part = hdRoot.begin(); part != hdRoot.end(); ++part) tail.push_back(part->wstring());
    bool hd = true;
    for (auto name = tail.rbegin(); name != tail.rend(); ++name) {
        if (!EqualsIgnoreCase(probe.filename().wstring(), *name)) {
            hd = false;
            break;
        }
        probe = probe.parent_path();
    }
    return hd ? probe : folder;
}

fs::path BoundGameRoot(const PayloadManifest& manifest) {
    return ResolveHostProfile(Route::Original, manifest.hostPath).gameRoot;
}

bool BindPackage(const fs::path& root, const fs::path& gameRoot, Logger& log, std::wstring& error) {
    PayloadManifest manifest;
    if (!LoadPayloadManifest(root, manifest, error)) return false;
    // Compare and substitute folders without a trailing separator: the resolved root ends in one,
    // a command-line argument usually does not, and a mismatch would eat the separator in AppConfig.
    const fs::path oldRoot = WithoutTrailingSeparator(BoundGameRoot(manifest));
    const fs::path newRoot = WithoutTrailingSeparator(fs::absolute(gameRoot));
    const fs::path relative = manifest.hostPath.lexically_normal().lexically_relative(oldRoot);
    if (relative.empty() || relative.begin()->wstring() == L"..") {
        error = L"the package's host binding is not inside its game folder: " + manifest.hostPath.wstring();
        return false;
    }
    const fs::path newHost = (newRoot / relative).lexically_normal();
    std::error_code probe;
    if (!fs::is_regular_file(newHost, probe)) {
        error = L"this is not the DRAGON BALL Z: KAKAROT folder (missing " + newHost.wstring() + L")";
        return false;
    }
    const fs::path newHd = ResolveHostProfile(Route::Hd, newHost).executable;
    if (EqualsIgnoreCase(manifest.hostPath.lexically_normal().wstring(), newHost.wstring()) &&
        (manifest.hostHdPath.empty() || EqualsIgnoreCase(manifest.hostHdPath.lexically_normal().wstring(), newHd.wstring()))) {
        log.W(L"Package already bound to " + newRoot.wstring());
        return true;
    }

    // Both profiles name the game folder in AppLocation and WorkingDirectory (JSON-escaped).
    const std::wstring reloaded = std::wstring(contract::kReloadedDirectory) + L"\\";
    const std::wstring profiles[] = {
        reloaded + L"Apps\\" + contract::kHostAppId + L"\\AppConfig.json",
        reloaded + contract::kHdAppsDirectory + L"\\" + contract::kHostAppId + L"\\AppConfig.json",
    };
    const std::wstring from = JsonEscape(oldRoot.wstring());
    const std::wstring to = JsonEscape(newRoot.wstring());
    for (const auto& profile : profiles) {
        std::string bytes;
        if (!ReadFileBytes(root / profile, bytes)) {
            error = L"cannot read " + profile;
            return false;
        }
        size_t count = 0;
        const std::wstring rebound = Replace(Utf8ToWide(bytes), from, to, count);
        if (count == 0) {
            error = profile + L" does not name the bound game folder " + oldRoot.wstring();
            return false;
        }
        if (!WriteUtf8FileAtomic(root / profile, WideToUtf8(rebound))) {
            error = L"cannot write " + profile;
            return false;
        }
    }

    std::string bytes;
    if (!ReadFileBytes(root / contract::kPayloadManifest, bytes)) {
        error = L"cannot read the payload manifest";
        return false;
    }
    std::wstring rewritten;
    for (const auto& line : SplitLines(Utf8ToWide(bytes))) {
        std::wstring out = line;
        if (line.rfind(L"host\t", 0) == 0) {
            out = L"host\t" + newHost.wstring();
        } else if (line.rfind(L"host-hd\t", 0) == 0) {
            out = L"host-hd\t" + newHd.wstring();
        } else if (line.rfind(L"file\t", 0) == 0) {
            // file <sha> <size> <class> <relative>
            const auto last = line.rfind(L'\t');
            const std::wstring path = line.substr(last + 1);
            for (const auto& profile : profiles) {
                if (!EqualsIgnoreCase(path, profile)) continue;
                std::wstring digest;
                uint64_t size = 0;
                if (!Sha256File(root / profile, digest, size, error)) return false;
                std::vector<std::wstring> fields;
                std::wstringstream parts(line);
                std::wstring field;
                while (std::getline(parts, field, L'\t')) fields.push_back(field);
                if (fields.size() != 5) {
                    error = L"unexpected manifest line for " + profile;
                    return false;
                }
                out = L"file\t" + digest + L"\t" + std::to_wstring(size) + L"\t" + fields[3] + L"\t" + fields[4];
            }
        }
        rewritten += out + L"\n";
    }
    if (!WriteUtf8FileAtomic(root / contract::kPayloadManifest, WideToUtf8(rewritten))) {
        error = L"cannot write the payload manifest";
        return false;
    }
    PayloadManifest check;
    if (!LoadPayloadManifest(root, check, error) || !VerifyPayload(root, check, log, error)) return false;
    log.W(L"Package bound to " + newRoot.wstring() + L" (was " + oldRoot.wstring() + L")");
    return true;
}

int CompareVersions(const std::wstring& left, const std::wstring& right, bool& comparable) {
    const auto parse = [](std::wstring text, std::vector<unsigned long>& parts) {
        if (!text.empty() && (text[0] == L'v' || text[0] == L'V')) text.erase(0, 1);
        if (text.empty()) return false;
        std::wstringstream stream(text);
        std::wstring part;
        while (std::getline(stream, part, L'.')) {
            if (part.empty() || part.size() > 9 ||
                !std::all_of(part.begin(), part.end(), [](wchar_t c) { return std::iswdigit(c) != 0; })) {
                return false;
            }
            parts.push_back(std::stoul(part));
        }
        return !parts.empty();
    };
    std::vector<unsigned long> a, b;
    comparable = parse(left, a) && parse(right, b);
    if (!comparable) return 0;
    const size_t count = std::max(a.size(), b.size());
    a.resize(count, 0);
    b.resize(count, 0);
    for (size_t i = 0; i < count; ++i) {
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

bool OfferUpdate(const std::wstring& installedVersion, const fs::path& gameRoot, Logger& log) {
    bool comparable = false;
    CompareVersions(installedVersion, installedVersion, comparable);
    if (!comparable) {
        log.W(L"Update check skipped: development build " + installedVersion);
        return false;
    }
    const std::wstring userAgent = L"KakarotAccess/" + installedVersion;
    const std::wstring latest = LatestTag(userAgent, log);
    if (latest.empty()) return false;
    if (CompareVersions(installedVersion, latest, comparable) >= 0 || !comparable) {
        log.W(L"Update check: " + installedVersion + L" is current (latest " + latest + L")");
        return false;
    }
    log.W(L"Update available: " + latest + L" (installed " + installedVersion + L")");
    const bool es = Spanish();
    const std::wstring question =
        es ? L"Hay una nueva versión de KakarotAccess: " + latest + L" (tienes la " + installedVersion +
                 L").\n\n¿Descargarla e instalarla ahora?\n\nSí: se abre el instalador, actualiza el mod y vuelve a "
                 L"iniciar el juego desde Steam.\nNo: jugar ahora con la versión actual."
           : L"A new version of KakarotAccess is out: " + latest + L" (you have " + installedVersion +
                 L").\n\nDownload and install it now?\n\nYes: the installer opens, updates the mod and starts the "
                 L"game again from Steam.\nNo: play now with the current version.";
    if (MessageBoxW(nullptr, question.c_str(), L"KakarotAccess",
                    MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND | MB_TOPMOST) != IDYES) {
        log.W(L"The player chose to play without updating");
        return false;
    }

    wchar_t temp[MAX_PATH + 1]{};
    GetTempPathW(MAX_PATH, temp);
    const fs::path installer = fs::path(temp) / L"KakarotAccessUpdate" / L"KakarotAccessInstaller.exe";
    bool started = false;
    if (Download(userAgent, kInstallerPath, installer, log)) {
        std::wstring command = L"\"" + installer.wstring() + L"\" --update \"" + WithoutTrailingSeparator(gameRoot).wstring() +
                               L"\" --wait-pid " + std::to_wstring(GetCurrentProcessId());
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (CreateProcessW(installer.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                           installer.parent_path().c_str(), &startup, &process)) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            started = true;
            log.W(L"Installer started for " + latest + L": " + command);
        } else {
            log.Err(L"Start installer", GetLastError());
        }
    }
    if (!started) {
        const wchar_t* failed = es ? L"No se pudo descargar la actualización. El juego se iniciará con la versión actual."
                                   : L"The update could not be downloaded. The game starts with the current version.";
        MessageBoxW(nullptr, failed, L"KakarotAccess", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
    }
    return started;
}

}  // namespace kakarot
