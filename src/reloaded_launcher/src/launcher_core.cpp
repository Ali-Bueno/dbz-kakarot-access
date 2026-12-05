#include "launcher_core.h"

#include <bcrypt.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <set>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")

namespace kakarot {

const wchar_t* ExitCodeName(ExitCode code) {
    switch (code) {
        case ExitCode::Success: return L"Success";
        case ExitCode::InvalidArguments: return L"InvalidArguments";
        case ExitCode::UnsupportedHost: return L"UnsupportedHost";
        case ExitCode::MissingPayload: return L"MissingPayload";
        case ExitCode::PointerLeaseUnavailable: return L"PointerLeaseUnavailable";
        case ExitCode::TargetUnavailable: return L"TargetUnavailable";
        case ExitCode::ArchitectureMismatch: return L"ArchitectureMismatch";
        case ExitCode::InjectionFailed: return L"InjectionFailed";
        case ExitCode::ResumeFailed: return L"ResumeFailed";
        case ExitCode::RuntimeUnavailable: return L"RuntimeUnavailable";
        case ExitCode::LegacyLoaderPresent: return L"LegacyLoaderPresent";
        case ExitCode::SteamUnavailable: return L"SteamUnavailable";
        case ExitCode::AlreadyRunning: return L"AlreadyRunning";
        case ExitCode::RelaunchedOutsideLauncher: return L"RelaunchedOutsideLauncher";
        case ExitCode::NativeStartupFailed: return L"NativeStartupFailed";
        case ExitCode::SteamAppIdConflict: return L"SteamAppIdConflict";
        case ExitCode::InternalError: return L"InternalError";
    }
    return L"Unknown";
}

// ---- logging -----------------------------------------------------------------------------------

void Logger::Open(const fs::path& directory, const wchar_t* fileName) {
    if (file_ != INVALID_HANDLE_VALUE) return;
    std::error_code error;
    fs::create_directories(directory, error);
    path_ = directory / fileName;
    // Keep exactly one previous log: a failed launch is usually reported after a retry.
    fs::path previous = path_;
    previous.replace_extension(L".previous.log");
    MoveFileExW(path_.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING);
    file_ = CreateFileW(path_.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
}

void Logger::Close() {
    if (file_ != INVALID_HANDLE_VALUE) {
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }
}

void Logger::W(const std::wstring& message) {
    if (file_ == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t prefix[48];
    swprintf_s(prefix, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] ", now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    std::string line = WideToUtf8(prefix + message) + "\r\n";
    DWORD written = 0;
    WriteFile(file_, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    FlushFileBuffers(file_);
}

void Logger::Err(const std::wstring& where, DWORD error) {
    W(where + L": error " + std::to_wstring(error) + L" (" + FormatWin32Error(error) + L")");
}

std::wstring Logger::FormatWin32Error(DWORD error) {
    if (error == 0) return L"no error";
    LPWSTR buffer = nullptr;
    DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                      FORMAT_MESSAGE_IGNORE_INSERTS,
                                  nullptr, error, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring result;
    if (length && buffer) {
        result.assign(buffer, length);
        while (!result.empty() && (result.back() == L'\n' || result.back() == L'\r' ||
                                   result.back() == L' ' || result.back() == L'.')) {
            result.pop_back();
        }
        LocalFree(buffer);
    }
    return result.empty() ? L"no message" : result;
}

// ---- strings, files and hashes -----------------------------------------------------------------

std::wstring ToLower(std::wstring value) {
    for (auto& character : value) character = static_cast<wchar_t>(towlower(character));
    return value;
}

bool EqualsIgnoreCase(const std::wstring& left, const std::wstring& right) {
    return left.size() == right.size() && _wcsicmp(left.c_str(), right.c_str()) == 0;
}

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                     static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), result.data(), length);
    return result;
}

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    int length = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(),
                        length, nullptr, nullptr);
    return result;
}

std::wstring JsonEscape(const std::wstring& value) {
    std::wstring result;
    result.reserve(value.size() + 8);
    for (wchar_t character : value) {
        switch (character) {
            case L'\\': result += L"\\\\"; break;
            case L'"': result += L"\\\""; break;
            case L'\n': result += L"\\n"; break;
            case L'\r': result += L"\\r"; break;
            case L'\t': result += L"\\t"; break;
            default:
                if (character < 0x20) {
                    wchar_t escaped[8];
                    swprintf_s(escaped, L"\\u%04x", static_cast<unsigned>(character));
                    result += escaped;
                } else {
                    result += character;
                }
        }
    }
    return result;
}

fs::path SelfPath() {
    std::vector<wchar_t> buffer(32768);
    DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    return fs::path(buffer.data(), buffer.data() + length);
}

bool IsReparsePoint(const fs::path& path) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool ReadFileBytes(const fs::path& path, std::string& content) {
    content.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart < (256LL << 20);
    if (ok) {
        content.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        ok = content.empty() ||
             (ReadFile(file, content.data(), static_cast<DWORD>(content.size()), &read, nullptr) &&
              read == content.size());
    }
    CloseHandle(file);
    if (!ok) content.clear();
    return ok;
}

bool WriteUtf8FileAtomic(const fs::path& path, const std::string& content) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    if (error) return false;
    fs::path temporary = path;
    temporary += L".kakarotaccess." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = content.empty() ||
              (WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written,
                         nullptr) &&
               written == content.size());
    if (ok) ok = FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (ok) {
        ok = MoveFileExW(temporary.c_str(), path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    }
    if (!ok) DeleteFileW(temporary.c_str());
    return ok;
}

namespace {

class Sha256 {
public:
    Sha256() {
        if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) {
            algorithm_ = nullptr;
            return;
        }
        DWORD objectLength = 0, returned = 0;
        if (BCryptGetProperty(algorithm_, BCRYPT_OBJECT_LENGTH,
                              reinterpret_cast<PUCHAR>(&objectLength), sizeof(objectLength),
                              &returned, 0) < 0) {
            return;
        }
        object_.resize(objectLength);
        if (BCryptCreateHash(algorithm_, &hash_, object_.data(), objectLength, nullptr, 0, 0) < 0) {
            hash_ = nullptr;
        }
    }
    ~Sha256() {
        if (hash_) BCryptDestroyHash(hash_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    bool Ok() const { return hash_ != nullptr; }
    bool Update(const void* data, ULONG length) {
        return BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)), length, 0) >= 0;
    }
    bool Finish(std::wstring& digest) {
        std::array<uint8_t, 32> bytes{};
        if (BCryptFinishHash(hash_, bytes.data(), static_cast<ULONG>(bytes.size()), 0) < 0) {
            return false;
        }
        static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
        digest.clear();
        for (uint8_t value : bytes) {
            digest.push_back(kHex[value >> 4]);
            digest.push_back(kHex[value & 0x0F]);
        }
        return true;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    std::vector<uint8_t> object_;
};

bool HashOpenFile(HANDLE file, std::wstring& digest, uint64_t& size, std::wstring& error) {
    Sha256 sha;
    if (!sha.Ok()) {
        error = L"SHA-256 provider unavailable";
        return false;
    }
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) {
        error = L"could not rewind: " + Logger::FormatWin32Error(GetLastError());
        return false;
    }
    std::vector<uint8_t> buffer(1 << 20);
    size = 0;
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
            error = L"read failed: " + Logger::FormatWin32Error(GetLastError());
            return false;
        }
        if (read == 0) break;
        if (!sha.Update(buffer.data(), read)) {
            error = L"hash update failed";
            return false;
        }
        size += read;
    }
    if (!sha.Finish(digest)) {
        error = L"hash finish failed";
        return false;
    }
    return true;
}

bool ReadPeMachineFromHandle(HANDLE file, uint16_t& machine, std::wstring& error) {
    LARGE_INTEGER zero{};
    SetFilePointerEx(file, zero, nullptr, FILE_BEGIN);
    std::array<uint8_t, 4096> header{};
    DWORD read = 0;
    if (!ReadFile(file, header.data(), static_cast<DWORD>(header.size()), &read, nullptr) ||
        read < 0x40 || header[0] != 'M' || header[1] != 'Z') {
        error = L"not a PE image";
        return false;
    }
    uint32_t offset = *reinterpret_cast<const uint32_t*>(header.data() + 0x3C);
    if (offset < 0x40 || offset + 24 > read ||
        *reinterpret_cast<const uint32_t*>(header.data() + offset) != 0x00004550) {
        error = L"invalid PE header";
        return false;
    }
    machine = *reinterpret_cast<const uint16_t*>(header.data() + offset + 4);
    uint16_t magic = *reinterpret_cast<const uint16_t*>(header.data() + offset + 24);
    if (machine == IMAGE_FILE_MACHINE_AMD64 && magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        error = L"AMD64 image without a PE32+ optional header";
        return false;
    }
    return true;
}

}  // namespace

bool Sha256File(const fs::path& path, std::wstring& digest, uint64_t& size, std::wstring& error) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = Logger::FormatWin32Error(GetLastError());
        return false;
    }
    bool ok = HashOpenFile(file, digest, size, error);
    CloseHandle(file);
    return ok;
}

bool ReadPeMachine(const fs::path& path, uint16_t& machine, std::wstring& error) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = Logger::FormatWin32Error(GetLastError());
        return false;
    }
    bool ok = ReadPeMachineFromHandle(file, machine, error);
    CloseHandle(file);
    return ok;
}

bool CanonicalPathsEqual(const fs::path& left, const fs::path& right) {
    std::error_code leftError, rightError;
    fs::path a = fs::canonical(left, leftError);
    fs::path b = fs::canonical(right, rightError);
    return !leftError && !rightError && EqualsIgnoreCase(a.wstring(), b.wstring());
}

// ---- payload manifest ----------------------------------------------------------------------------

namespace {

std::vector<std::wstring> SplitTabs(const std::wstring& line) {
    std::vector<std::wstring> fields;
    size_t start = 0;
    for (;;) {
        size_t tab = line.find(L'\t', start);
        if (tab == std::wstring::npos) {
            fields.push_back(line.substr(start));
            return fields;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

bool IsHex64(const std::wstring& value) {
    if (value.size() != 64) return false;
    return std::all_of(value.begin(), value.end(), [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F');
    });
}

bool IsSafeRelative(const std::wstring& relative) {
    if (relative.empty() || relative.front() == L'\\' || relative.find(L':') != std::wstring::npos ||
        relative.find(L'/') != std::wstring::npos) {
        return false;
    }
    size_t start = 0;
    for (;;) {
        size_t slash = relative.find(L'\\', start);
        std::wstring part = relative.substr(start, slash == std::wstring::npos ? std::wstring::npos
                                                                                 : slash - start);
        if (part.empty() || part == L"." || part == L"..") return false;
        if (slash == std::wstring::npos) return true;
        start = slash + 1;
    }
}

std::wstring Slashes(std::wstring value) {
    std::replace(value.begin(), value.end(), L'/', L'\\');
    return value;
}

struct RequiredFile {
    std::wstring relative;
    bool amd64;
};

std::vector<RequiredFile> RequiredFiles() {
    using namespace contract;
    const std::wstring reloaded = std::wstring(kReloadedDirectory) + L"\\";
    const std::wstring mod = reloaded + L"Mods\\" + kModDirectory + L"\\";
    const std::wstring resources = mod + kResourcesDirectory + L"\\";
    const std::wstring runtime = std::wstring(kRuntimeDirectory) + L"\\";
    std::vector<RequiredFile> files;
    for (const auto& loader : kLoaderFiles) files.push_back({reloaded + Slashes(loader.path), loader.amd64});
    files.push_back({reloaded + kReloadedPortableMarker, false});
    files.push_back({reloaded + L"Apps\\" + kHostAppId + L"\\AppConfig.json", false});
    files.push_back({reloaded + kHdAppsDirectory + L"\\" + kHostAppId + L"\\AppConfig.json", false});
    files.push_back({reloaded + L"User\\Mods\\.keep", false});
    files.push_back({reloaded + L"User\\Misc\\.keep", false});
    files.push_back({reloaded + L"Plugins\\.keep", false});
    files.push_back({mod + L"ModConfig.json", false});
    files.push_back({mod + kNativeDll64, true});
    for (const auto* file : kRequiredResources) files.push_back({resources + Slashes(file), false});
    files.push_back({resources + kPrismDll, true});
    files.push_back({runtime + Slashes(kHostfxrRelative), true});
    for (const auto* runtimeFile : kRuntimeRequiredFiles) files.push_back({runtime + Slashes(runtimeFile), false});
    return files;
}

}  // namespace

bool LoadPayloadManifest(const fs::path& root, PayloadManifest& manifest, std::wstring& error) {
    manifest = {};
    std::string raw;
    fs::path path = root / contract::kPayloadManifest;
    if (!ReadFileBytes(path, raw)) {
        error = L"payload manifest is missing or unreadable: " + path.wstring();
        return false;
    }
    std::wstring text = Utf8ToWide(raw);
    if (text.empty()) {
        error = L"payload manifest is empty or not UTF-8";
        return false;
    }
    std::set<std::wstring> seen;
    size_t start = 0;
    size_t lineNumber = 0;
    bool header = false;
    while (start < text.size()) {
        size_t end = text.find(L'\n', start);
        std::wstring line = text.substr(start, end == std::wstring::npos ? std::wstring::npos
                                                                         : end - start);
        start = end == std::wstring::npos ? text.size() : end + 1;
        ++lineNumber;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.empty()) continue;
        auto fields = SplitTabs(line);
        std::wstring where = L"payload manifest line " + std::to_wstring(lineNumber);
        if (!header) {
            if (fields.size() != 2 || fields[0] != L"kakarotaccess-payload" || fields[1] != L"1") {
                error = where + L": unsupported header";
                return false;
            }
            header = true;
            continue;
        }
        if (fields[0] == L"version" && fields.size() == 2) {
            manifest.packageVersion = fields[1];
        } else if (fields[0] == L"host" && fields.size() == 2) {
            manifest.hostPath = fields[1];
        } else if (fields[0] == L"host-hd" && fields.size() == 2) {
            manifest.hostHdPath = fields[1];
        } else if (fields[0] == L"file" && fields.size() == 5) {
            PayloadEntry entry;
            entry.sha256 = fields[1];
            if (!IsHex64(entry.sha256)) {
                error = where + L": invalid SHA-256";
                return false;
            }
            wchar_t* parsedEnd = nullptr;
            errno = 0;
            entry.size = wcstoull(fields[2].c_str(), &parsedEnd, 10);
            if (errno != 0 || fields[2].empty() || parsedEnd != fields[2].c_str() + fields[2].size()) {
                error = where + L": invalid size";
                return false;
            }
            if (fields[3] == L"critical") entry.critical = true;
            else if (fields[3] != L"normal") {
                error = where + L": invalid verification class";
                return false;
            }
            entry.relative = fields[4];
            if (!IsSafeRelative(entry.relative)) {
                error = where + L": unsafe relative path";
                return false;
            }
            if (!seen.insert(ToLower(entry.relative)).second) {
                error = where + L": duplicate path " + entry.relative;
                return false;
            }
            manifest.entries.push_back(std::move(entry));
        } else {
            error = where + L": unknown record";
            return false;
        }
    }
    if (!header || manifest.hostPath.empty() || manifest.entries.empty()) {
        error = L"payload manifest lacks its header, host binding or file list";
        return false;
    }
    if (!manifest.hostPath.is_absolute() ||
        (!manifest.hostHdPath.empty() && !manifest.hostHdPath.is_absolute())) {
        error = L"payload manifest host binding is not an absolute path";
        return false;
    }
    return true;
}

bool VerifyPayload(const fs::path& root, const PayloadManifest& manifest, Logger& log,
                   std::wstring& error) {
    std::set<std::wstring> listed;
    uint64_t hashed = 0;
    for (const auto& entry : manifest.entries) {
        listed.insert(ToLower(entry.relative));
        fs::path path = root / entry.relative;
        std::error_code fsError;
        if (!fs::is_regular_file(path, fsError) || fsError) {
            error = L"missing file: " + entry.relative;
            return false;
        }
        if (IsReparsePoint(path)) {
            error = L"file is a reparse point: " + entry.relative;
            return false;
        }
        uint64_t size = fs::file_size(path, fsError);
        if (fsError || size != entry.size) {
            error = L"size differs: " + entry.relative;
            return false;
        }
        if (entry.critical) {
            std::wstring digest, hashError;
            uint64_t hashedSize = 0;
            if (!Sha256File(path, digest, hashedSize, hashError)) {
                error = L"cannot hash " + entry.relative + L": " + hashError;
                return false;
            }
            if (digest != entry.sha256) {
                error = L"SHA-256 differs: " + entry.relative;
                return false;
            }
            hashed += hashedSize;
        }
    }

    for (const auto& required : RequiredFiles()) {
        const std::wstring key = ToLower(required.relative);
        auto entry = std::find_if(manifest.entries.begin(), manifest.entries.end(),
                                  [&key](const PayloadEntry& e) { return ToLower(e.relative) == key; });
        if (entry == manifest.entries.end()) {
            error = L"payload manifest omits required file: " + required.relative;
            return false;
        }
        if (!entry->critical && required.amd64) {
            error = L"required binary is not hash-verified: " + required.relative;
            return false;
        }
        if (required.amd64) {
            uint16_t machine = 0;
            std::wstring peError;
            if (!ReadPeMachine(root / required.relative, machine, peError) ||
                machine != IMAGE_FILE_MACHINE_AMD64) {
                error = L"required binary is not x64: " + required.relative +
                        (peError.empty() ? L"" : L" (" + peError + L")");
                return false;
            }
        }
    }

#ifndef KA_LAUNCHER_TEST_BUILD
    // The official Reloaded 1.30.3 loader files, pinned at build time. A launch never proceeds with
    // a different bootstrapper or loader, even if the manifest was regenerated around it.
    const std::wstring reloaded = std::wstring(contract::kReloadedDirectory) + L"\\";
    const std::wstring sharedHooks = reloaded + L"Mods\\" + contract::kSharedHooksDirectory + L"\\";
    const auto verifyPins = [&](const auto& pins, const std::wstring& prefix) {
        for (const auto& pin : pins) {
            const std::wstring relative = prefix + Slashes(pin.path);
            const auto key = ToLower(relative);
            const auto entry = std::find_if(manifest.entries.begin(), manifest.entries.end(),
                                            [&key](const PayloadEntry& e) { return ToLower(e.relative) == key; });
            if (entry == manifest.entries.end() || !entry->critical || entry->size != pin.size ||
                entry->sha256 != pin.sha256) {
                error = L"Reloaded dependency file differs from its official pin: " + relative;
                return false;
            }
        }
        return true;
    };
    if (!verifyPins(contract::kLoaderFiles, reloaded) ||
        !verifyPins(contract::kSharedHooksFiles, sharedHooks)) return false;
#endif

    // Reloaded loads universal mods as well as the application profile.
    std::error_code fsError;
    fs::path mods = root / contract::kReloadedDirectory / L"Mods";
    for (const auto& item : fs::directory_iterator(mods, fsError)) {
        const auto name = item.path().filename().wstring();
        if (!item.is_directory() || IsReparsePoint(item.path()) ||
            (!EqualsIgnoreCase(name, contract::kModDirectory) &&
             !EqualsIgnoreCase(name, contract::kSharedHooksDirectory))) {
            error = L"unexpected entry in the Reloaded Mods folder: " + item.path().filename().wstring();
            return false;
        }
    }
    if (fsError) {
        error = L"cannot enumerate the Reloaded Mods folder";
        return false;
    }
    // One profile directory per route, each holding exactly the shared AppId's profile. The lease
    // exposes only the selected one to Reloaded (see ReloadedPointerContent).
    for (const wchar_t* appsName : {L"Apps", contract::kHdAppsDirectory}) {
        fs::path apps = root / contract::kReloadedDirectory / appsName;
        for (const auto& item : fs::directory_iterator(apps, fsError)) {
            if (!item.is_directory() || IsReparsePoint(item.path()) ||
                !EqualsIgnoreCase(item.path().filename().wstring(), contract::kHostAppId)) {
                error = L"unexpected entry in the Reloaded " + std::wstring(appsName) + L" folder: " +
                        item.path().filename().wstring();
                return false;
            }
        }
        if (fsError) {
            error = L"cannot enumerate the Reloaded " + std::wstring(appsName) + L" folder";
            return false;
        }
    }

    log.W(L"Payload verified: " + std::to_wstring(manifest.entries.size()) + L" files, " +
          std::to_wstring(hashed) + L" bytes hashed, package " + manifest.packageVersion);
    return true;
}

// ---- routes, hosts, legacy loader, Steam ---------------------------------------------------------

const wchar_t* RouteName(Route route) { return route == Route::Hd ? L"hd" : L"original"; }

namespace {

#ifdef KA_LAUNCHER_TEST_BUILD
// Fixture identities compiled into TEST builds only: hash match, any size.
bool TestIdentity(const std::wstring& digest, const wchar_t* fixture) {
    return fixture[0] != L'\0' && digest == fixture;
}
#endif

std::wstring KnownEditionLabel(const std::wstring& digest) {
    if (digest == contract::kHostSha256) return contract::kHostLabel;
    if (digest == contract::kHdSha256) return contract::kHdLabel;
    return {};
}

}  // namespace

HostProfile ResolveHostProfile(Route route, const fs::path& boundOriginalExecutable) {
    HostProfile profile;
    profile.route = route;
    const fs::path originalRoot =
        (boundOriginalExecutable.parent_path() / contract::kHostGameRootRelative).lexically_normal();
    if (route == Route::Original) {
        profile.label = contract::kHostLabel;
        profile.executable = boundOriginalExecutable;
        profile.gameRoot = originalRoot;
        profile.wrapper = (originalRoot / contract::kHostBootstrapLauncher).lexically_normal();
        profile.wrapperSha256 = contract::kHostBootstrapLauncherSha256;
        profile.wrapperSize = contract::kHostBootstrapLauncherSize;
        profile.sha256 = contract::kHostSha256;
        profile.size = contract::kHostSize;
        profile.engine = contract::kHostEngine;
        profile.launchArguments = contract::kHostLaunchArguments;
        profile.workingDirectory = originalRoot;
        profile.appsDirectory = L"Apps";
    } else {
        // The HD build lives inside the same Steam install at a fixed relative location, with the
        // same wrapper/shipping layout one level down. Its working directory follows the same rule
        // as the original (the folder holding its own AT.exe); build.ps1 refuses any other policy.
        profile.label = contract::kHdLabel;
        profile.executable = (originalRoot / contract::kHdExecutable).lexically_normal();
        profile.gameRoot = (originalRoot / contract::kHdRootRelative).lexically_normal();
        profile.wrapper = (originalRoot / contract::kHdBootstrapLauncher).lexically_normal();
        profile.wrapperSha256 = contract::kHdBootstrapLauncherSha256;
        profile.wrapperSize = contract::kHdBootstrapLauncherSize;
        profile.sha256 = contract::kHdSha256;
        profile.size = contract::kHdSize;
        profile.engine = contract::kHdEngine;
        profile.launchArguments = contract::kHdLaunchArguments;
        profile.workingDirectory = profile.gameRoot;
        profile.appsDirectory = contract::kHdAppsDirectory;
    }
    return profile;
}

ExitCode ValidateHost(const HostProfile& profile, HostIdentity& identity, HANDLE& lockHandle,
                      Logger& log, std::wstring& userMessage) {
    identity = {};
    identity.profile = profile;
    lockHandle = INVALID_HANDLE_VALUE;
    const fs::path& path = profile.executable;
    log.W(L"Route " + std::wstring(RouteName(profile.route)) + L" (" + profile.label + L", " + profile.engine +
          L"); executable " + path.wstring());
    if (!path.is_absolute() || !EqualsIgnoreCase(path.filename().wstring(), contract::kHostExecutableName)) {
        userMessage = L"The package is bound to an unexpected game executable:\n" + path.wstring();
        return ExitCode::UnsupportedHost;
    }
    if (IsReparsePoint(path)) {
        userMessage = L"The game executable is a link, not the installed file:\n" + path.wstring();
        return ExitCode::UnsupportedHost;
    }
    // Deny writers while we hash and start it, so the verified file is the one that runs.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        log.Err(L"Open game executable", error);
        userMessage = L"The " + profile.label + L" game executable was not found or could not be opened:\n" +
                      path.wstring();
        return ExitCode::TargetUnavailable;
    }
    uint16_t machine = 0;
    std::wstring peError;
    if (!ReadPeMachineFromHandle(file, machine, peError)) {
        CloseHandle(file);
        log.W(L"Host PE validation failed: " + peError);
        userMessage = L"The game executable is not a valid Windows program:\n" + path.wstring();
        return ExitCode::UnsupportedHost;
    }
    if (machine != IMAGE_FILE_MACHINE_AMD64) {
        CloseHandle(file);
        userMessage = L"The game executable is not the 64-bit build this package supports.";
        return ExitCode::ArchitectureMismatch;
    }
    std::wstring digest, hashError;
    uint64_t size = 0;
    if (!HashOpenFile(file, digest, size, hashError)) {
        CloseHandle(file);
        log.W(L"Host hash failed: " + hashError);
        userMessage = L"The game executable could not be read.";
        return ExitCode::TargetUnavailable;
    }
    log.W(L"Host SHA-256 " + digest + L", size " + std::to_wstring(size) + L" (pinned " + profile.sha256 +
          L", " + std::to_wstring(profile.size) + L")");
    bool supported = digest == profile.sha256 && size == profile.size;
#ifdef KA_LAUNCHER_TEST_BUILD
    supported = supported || TestIdentity(digest, profile.route == Route::Hd ? KA_TEST_HD_HOST_SHA256
                                                                              : KA_TEST_HOST_SHA256);
#endif
    if (!supported) {
        CloseHandle(file);
        const std::wstring known = KnownEditionLabel(digest);
        identity.unknownBuild = known.empty();
        userMessage = known.empty()
            ? L"This game executable is not the supported " + profile.label + L" Steam x64 build.\n"
              L"SHA-256: " + digest
            : L"The executable at this location is the " + known + L" build, but the " + profile.label +
              L" build was selected. The package binding and the game folder disagree.";
        return ExitCode::UnsupportedHost;
    }

    identity.sha256 = digest;
    identity.size = size;
    std::error_code fsError;
    if (!fs::is_regular_file(profile.wrapper, fsError)) {
        CloseHandle(file);
        userMessage = L"The game folder does not have the Steam layout for the " + profile.label +
                      L" build (its AT.exe is missing):\n" + profile.wrapper.wstring();
        return ExitCode::UnsupportedHost;
    }
    lockHandle = file;
    log.W(L"Host validated: " + profile.label + L" Steam x64 executable (" + profile.engine +
          L"); game root " + profile.gameRoot.wstring());
    return ExitCode::Success;
}

bool LaunchWithoutAccessibility(const HostProfile& profile, Logger& log) {
    std::wstring command = L"\"" + profile.wrapper.wstring() + L"\"";
    std::vector<wchar_t> buffer(command.begin(), command.end());
    buffer.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    log.W(L"Starting the game without accessibility: " + command);
    if (!CreateProcessW(profile.wrapper.c_str(), buffer.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        profile.gameRoot.c_str(), &startup, &process)) {
        log.Err(L"CreateProcessW(without accessibility)", GetLastError());
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

bool RouteSteamCommand(const fs::path& steamCommand, const fs::path& boundOriginalExecutable,
                       Route& route, Logger& log, std::wstring& userMessage) {
    for (Route candidate : {Route::Original, Route::Hd}) {
        const HostProfile profile = ResolveHostProfile(candidate, boundOriginalExecutable);
        if (!CanonicalPathsEqual(steamCommand, profile.wrapper)) continue;
        std::wstring digest, error;
        uint64_t size = 0;
        if (!Sha256File(profile.wrapper, digest, size, error)) {
            log.W(L"Steam launch wrapper could not be read: " + profile.wrapper.wstring() + L": " + error);
            userMessage = L"Steam's launch command points at " + profile.label +
                          L"'s launcher, but that file could not be read.";
            return false;
        }
        bool pinned = digest == profile.wrapperSha256 && size == profile.wrapperSize;
#ifdef KA_LAUNCHER_TEST_BUILD
        pinned = pinned || TestIdentity(digest, candidate == Route::Hd ? KA_TEST_HD_WRAPPER_SHA256
                                                                        : KA_TEST_WRAPPER_SHA256);
#endif
        if (!pinned) {
            log.W(L"Steam launch wrapper " + profile.wrapper.wstring() + L" is not the pinned file (SHA-256 " +
                  digest + L", size " + std::to_wstring(size) + L")");
            userMessage = L"Steam's launch command points at " + profile.label +
                          L"'s launcher, but that file is not the known Steam build.";
            return false;
        }
        route = candidate;
        log.W(L"Steam supplied the " + profile.label + L" launch wrapper (pinned): " + profile.wrapper.wstring());
        return true;
    }
    log.W(L"Steam command matches neither Kakarot launch wrapper: " + steamCommand.wstring());
    userMessage = L"Steam did not supply a supported DRAGON BALL Z: KAKAROT launch command:\n" +
                  steamCommand.wstring();
    return false;
}

namespace {

bool ContainsUe4ssMarker(const std::string& bytes) {
    static constexpr char kAscii[] = "ue4ss";
    const size_t length = sizeof(kAscii) - 1;
    for (size_t index = 0; index + length <= bytes.size(); ++index) {
        bool ascii = true;
        for (size_t k = 0; k < length && ascii; ++k) {
            ascii = static_cast<char>(tolower(static_cast<unsigned char>(bytes[index + k]))) == kAscii[k];
        }
        if (ascii) return true;
        if (index + length * 2 <= bytes.size()) {
            bool wide = true;
            for (size_t k = 0; k < length && wide; ++k) {
                wide = bytes[index + 2 * k + 1] == 0 &&
                       static_cast<char>(tolower(static_cast<unsigned char>(bytes[index + 2 * k]))) == kAscii[k];
            }
            if (wide) return true;
        }
    }
    return false;
}

}  // namespace

bool DetectLegacyLoader(const fs::path& executableDirectory, std::wstring& finding) {
    finding.clear();
    std::error_code error;
    bool loaderPresent = false;
    std::wstring loaderName;
    for (const auto* loader : contract::kLegacyLoaderFiles) {
        if (fs::exists(executableDirectory / loader, error)) {
            loaderPresent = true;
            loaderName = loader;
        }
    }
    for (const auto* proxy : contract::kLegacyProxyNames) {
        fs::path path = executableDirectory / proxy;
        if (!fs::is_regular_file(path, error)) continue;
        std::string bytes;
        if (ReadFileBytes(path, bytes) && ContainsUe4ssMarker(bytes)) {
            finding = std::wstring(proxy) + L" loads UE4SS";
            return true;
        }
        if (loaderPresent) {
            finding = std::wstring(proxy) + L" is present beside " + loaderName;
            return true;
        }
    }
    return false;
}

bool IsSteamRunning(std::wstring& diagnostic) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", 0, KEY_READ,
                      &key) != ERROR_SUCCESS) {
        diagnostic = L"Steam has never run for this Windows user";
        return false;
    }
    DWORD pid = 0, type = 0, size = sizeof(pid);
    LSTATUS status = RegQueryValueExW(key, L"pid", nullptr, &type, reinterpret_cast<LPBYTE>(&pid), &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_DWORD || pid == 0) {
        diagnostic = L"Steam is not running";
        return false;
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) {
        diagnostic = L"Steam's recorded process is gone";
        return false;
    }
    std::vector<wchar_t> buffer(32768);
    DWORD length = static_cast<DWORD>(buffer.size());
    bool alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    bool named = QueryFullProcessImageNameW(process, 0, buffer.data(), &length) &&
                 EqualsIgnoreCase(fs::path(buffer.data(), buffer.data() + length).filename().wstring(),
                                  L"steam.exe");
    CloseHandle(process);
    if (!alive || !named) {
        diagnostic = L"Steam's recorded process is not running";
        return false;
    }
    diagnostic = L"Steam is running (pid " + std::to_wstring(pid) + L")";
    return true;
}

bool IsHostAlreadyRunning(const fs::path& executable, DWORD& processId) {
    processId = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found;
         more = Process32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szExeFile, executable.filename().c_str()) != 0) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        std::vector<wchar_t> buffer(32768);
        DWORD length = static_cast<DWORD>(buffer.size());
        if (QueryFullProcessImageNameW(process, 0, buffer.data(), &length) &&
            CanonicalPathsEqual(fs::path(buffer.data(), buffer.data() + length), executable)) {
            processId = entry.th32ProcessID;
            found = true;
        }
        CloseHandle(process);
    }
    CloseHandle(snapshot);
    return found;
}

// ---- Reloaded pointer lease ------------------------------------------------------------------------

std::string ReloadedPointerContent(const fs::path& reloadedRoot, const std::wstring& appsDirectory) {
    auto quoted = [](const fs::path& path) { return L"\"" + JsonEscape(path.wstring()) + L"\""; };
    std::wstring content =
        L"{\n"
        L"  \"LoaderPath32\": \"\",\n"
        L"  \"LoaderPath64\": " + quoted(reloadedRoot / L"Loader" / L"X64" / L"Reloaded.Mod.Loader.dll") + L",\n"
        L"  \"LauncherPath\": \"\",\n"
        L"  \"Bootstrapper32Path\": \"\",\n"
        L"  \"Bootstrapper64Path\": " + quoted(reloadedRoot / L"Loader" / L"X64" / L"Bootstrapper" /
                                               L"Reloaded.Mod.Loader.Bootstrapper.dll") + L",\n"
        L"  \"ApplicationConfigDirectory\": " + quoted(reloadedRoot / appsDirectory) + L",\n"
        L"  \"ModUserConfigDirectory\": " + quoted(reloadedRoot / L"User" / L"Mods") + L",\n"
        L"  \"MiscConfigDirectory\": " + quoted(reloadedRoot / L"User" / L"Misc") + L",\n"
        L"  \"PluginConfigDirectory\": " + quoted(reloadedRoot / L"Plugins") + L",\n"
        L"  \"ModConfigDirectory\": " + quoted(reloadedRoot / L"Mods") + L",\n"
        L"  \"EnabledPlugins\": [],\n"
        L"  \"FirstLaunch\": false,\n"
        L"  \"ShowConsole\": false\n"
        L"}\n";
    return WideToUtf8(content);
}

fs::path DefaultReloadedPointerPath() {
    // Reloaded's bootstrapper reads exactly this file (SHGetSpecialFolderPathW CSIDL_APPDATA +
    // \Reloaded-Mod-Loader-II\ReloadedII.json); it has no portable alternative for injection.
    PWSTR roaming = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) return {};
    fs::path result = fs::path(roaming) / L"Reloaded-Mod-Loader-II" / L"ReloadedII.json";
    CoTaskMemFree(roaming);
    return result;
}

ReloadedPointerLease::ReloadedPointerLease(const fs::path& reloadedRoot, const std::wstring& appsDirectory,
                                           const fs::path& pointerPath, Logger& log, DWORD waitMilliseconds)
    : pointer_(pointerPath), log_(&log) {
    if (pointer_.empty()) {
        Fail(L"Reloaded pointer path is unavailable.");
        return;
    }
    // Same mutex name as Blind Soldier's lease (FNV-1a over the lower-cased pointer path), so the
    // two portable packages serialize on the one shared Reloaded pointer instead of interleaving.
    unsigned long long hash = 1469598103934665603ULL;
    for (wchar_t character : ToLower(pointer_.wstring())) {
        hash ^= static_cast<unsigned long long>(character);
        hash *= 1099511628211ULL;
    }
    std::wstring mutexName = L"Local\\BlindSoldier.ReloadedPointer." + std::to_wstring(hash);
    mutex_ = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (!mutex_) {
        Fail(L"Could not create the Reloaded pointer mutex: " + Logger::FormatWin32Error(GetLastError()));
        return;
    }
    DWORD wait = WaitForSingleObject(mutex_, waitMilliseconds);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        Fail(wait == WAIT_TIMEOUT ? L"Another Reloaded game session is still running."
                                  : L"Could not acquire the Reloaded pointer mutex.");
        return;
    }
    ownsMutex_ = true;
    if (wait == WAIT_ABANDONED) log_->W(L"Pointer lease: recovered an abandoned mutex");

    content_ = ReloadedPointerContent(reloadedRoot, appsDirectory);
    // Any pointer this package could have written (either route) counts as ours when recovering an
    // interrupted session; otherwise a stale HD pointer would be preserved as the user's "original".
    const std::string ownVariants[] = {
        ReloadedPointerContent(reloadedRoot, L"Apps"),
        ReloadedPointerContent(reloadedRoot, contract::kHdAppsDirectory)};
    const auto isOurs = [&ownVariants](const std::string& current) {
        return current == ownVariants[0] || current == ownVariants[1];
    };
    std::error_code error;
    fs::create_directories(pointer_.parent_path(), error);
    if (error) {
        Fail(L"Could not create the Reloaded pointer directory.");
        return;
    }
    backup_ = pointer_;
    backup_ += L".kakarotaccess_backup";

    if (fs::exists(backup_, error)) {
        // A previous session ended without restoring (crash or forced termination).
        if (fs::exists(pointer_, error)) {
            std::string current;
            if (!ReadFileBytes(pointer_, current) || !isOurs(current)) {
                Fail(L"A KakarotAccess pointer backup and a different Reloaded pointer both exist. "
                     L"Nothing was changed.\nBackup: " + backup_.wstring());
                return;
            }
        }
        if (!MoveFileExW(backup_.c_str(), pointer_.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            Fail(L"Could not recover the previous Reloaded pointer backup.");
            return;
        }
        log_->W(L"Pointer lease: recovered the durable backup from an interrupted session");
    } else if (fs::exists(pointer_, error)) {
        std::string current;
        if (ReadFileBytes(pointer_, current) && isOurs(current)) {
            if (!DeleteFileW(pointer_.c_str())) {
                Fail(L"Could not remove an abandoned KakarotAccess pointer.");
                return;
            }
            log_->W(L"Pointer lease: removed an abandoned KakarotAccess pointer");
        }
    }
    if (fs::exists(pointer_, error)) {
        if (!MoveFileExW(pointer_.c_str(), backup_.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            Fail(L"Could not back up the existing Reloaded pointer.");
            return;
        }
        hadOriginal_ = true;
    }
    if (!WriteUtf8FileAtomic(pointer_, content_)) {
        RestoreAfterFailedWrite();
        Fail(L"Could not write the temporary Reloaded pointer.");
        return;
    }
    ready_ = true;
    log_->W(L"Pointer lease: active at " + pointer_.wstring() + L"; ApplicationConfigDirectory = " +
            (reloadedRoot / appsDirectory).wstring() +
            (hadOriginal_ ? L" (original preserved as backup)" : L" (no original pointer)"));
}

ReloadedPointerLease::~ReloadedPointerLease() {
    Release();
}

void ReloadedPointerLease::Release() {
    if (ready_) {
        std::string current;
        bool stillOurs = ReadFileBytes(pointer_, current) && current == content_;
        if (!stillOurs) {
            log_->W(L"Pointer lease: pointer changed externally; preserving it and the backup");
        } else if (hadOriginal_) {
            if (MoveFileExW(backup_.c_str(), pointer_.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                log_->W(L"Pointer lease: restored the original Reloaded pointer");
            } else {
                log_->Err(L"Pointer lease: restore original", GetLastError());
            }
        } else if (DeleteFileW(pointer_.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) {
            log_->W(L"Pointer lease: removed the temporary pointer");
        } else {
            log_->Err(L"Pointer lease: remove temporary pointer", GetLastError());
        }
    }
    if (ownsMutex_) ReleaseMutex(mutex_);
    if (mutex_) CloseHandle(mutex_);
    ready_ = false;
    ownsMutex_ = false;
    mutex_ = nullptr;
}

void ReloadedPointerLease::Fail(const std::wstring& diagnostic) {
    diagnostic_ = diagnostic;
    if (log_) log_->W(L"Pointer lease: " + diagnostic);
}

void ReloadedPointerLease::RestoreAfterFailedWrite() {
    if (!hadOriginal_) return;
    if (MoveFileExW(backup_.c_str(), pointer_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        hadOriginal_ = false;
        log_->W(L"Pointer lease: restored the original after a failed write");
    } else {
        log_->Err(L"Pointer lease: restore after failed write", GetLastError());
    }
}

}  // namespace kakarot
