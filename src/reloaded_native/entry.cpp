#include "core_abi.h"
#include "launch_protocol.h"
#include "ue421.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <MinHook.h>

#include <array>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#if KAKAROT_HOT_RELOAD
#include "dev_host.h"
#endif

namespace {
struct GameBuild
{
    kakarot::Edition edition;
    const char* label;
    std::uintmax_t size;
    std::array<unsigned char, 32> sha256;
    std::uintptr_t tick_rva;
    std::uintptr_t viewport_vtable_rva;
    std::array<std::uint8_t, 19> tick_signature;
};
constexpr GameBuild original_build{
    kakarot::Edition::Original, "original (UE4.21)", 99'909'192,
    {0x8d, 0xdd, 0xfe, 0x8b, 0x35, 0xc6, 0x61, 0x2b,
     0x77, 0x55, 0x93, 0x66, 0x75, 0x23, 0x1d, 0x1c,
     0x87, 0xf3, 0x09, 0x24, 0x5a, 0xbb, 0x6a, 0x87,
     0x8c, 0x6a, 0x80, 0xe9, 0x7e, 0xdd, 0xa8, 0x26},
    0x2d6e930, 0x4c49290,
    {0x40, 0x56, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8d, 0xb1, 0xa0,
     0x02, 0x00, 0x00, 0x48, 0x89, 0x6c, 0x24, 0x48, 0xff},
};
constexpr GameBuild hd_build{
    kakarot::Edition::Hd, "HD (UE4.27)", 121'276'928,
    {0xa0, 0x6c, 0x71, 0xdb, 0x49, 0x3e, 0xc8, 0xb2,
     0x18, 0x84, 0x2b, 0xf5, 0x8e, 0xc3, 0x01, 0xf7,
     0xb3, 0x16, 0x36, 0x0e, 0x5d, 0x95, 0xee, 0xa4,
     0x16, 0xae, 0x8c, 0x80, 0x8f, 0xdb, 0x79, 0x62},
    0x4073eb0, 0x5d86560,
    {0x40, 0x56, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8d, 0xb1, 0xf0,
     0x02, 0x00, 0x00, 0x48, 0x89, 0x6c, 0x24, 0x48, 0xff},
};
constexpr std::array<std::uint8_t, 15> name_signature{
    0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x05, 0xdd, 0xfa, 0xcd,
    0x03, 0x48, 0x85, 0xc0, 0x75,
};

using ViewportTick = void(*)(std::uintptr_t viewport, float seconds);
ViewportTick original_tick{};
std::atomic<bool> started{};
std::uintptr_t image_base{};
const GameBuild* active_build{};
std::atomic<DWORD> game_thread{};
std::filesystem::path mod_root;
std::filesystem::path log_path;
std::filesystem::path user_data;
std::wstring mod_root_text;
std::wstring log_path_text;
std::wstring user_data_text;
kakarot::core_abi::Host core_host{};
std::atomic<bool> hook_ready{};
bool core_started{};
bool core_failed{};
bool ready_signaled{};

std::filesystem::path module_path(HMODULE module)
{
    std::wstring buffer(32768, L'\0');
    const auto size = GetModuleFileNameW(module, buffer.data(),
                                        static_cast<DWORD>(buffer.size()));
    if (!size || size >= buffer.size()) return {};
    buffer.resize(size);
    return buffer;
}

void diagnostic(std::string_view message)
{
    std::ofstream file(log_path, std::ios::app);
    if (file) file << "[KakarotAccess.Reloaded] " << message << '\n';
}

void signal_ready()
{
    using namespace kakarot::launch_protocol;
    std::array<wchar_t, 128> name{};
    const auto size = GetEnvironmentVariableW(ready_variable, name.data(),
                                               static_cast<DWORD>(name.size()));
    if (!size || size >= name.size() ||
        !std::wstring_view(name.data(), size).starts_with(ready_prefix))
        return;
    SetEnvironmentVariableW(ready_variable, nullptr);
    const HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, name.data());
    if (event) {
        SetEvent(event);
        CloseHandle(event);
    }
}

const GameBuild* identify_executable(const std::filesystem::path& path)
{
    std::error_code error;
    const auto win64 = path.parent_path();
    const auto content = win64.parent_path().parent_path();
    if (_wcsicmp(path.filename().c_str(), L"AT-Win64-Shipping.exe") != 0 ||
        _wcsicmp(win64.filename().c_str(), L"Win64") != 0 ||
        _wcsicmp(win64.parent_path().filename().c_str(), L"Binaries") != 0 ||
        _wcsicmp(content.filename().c_str(), L"AT") != 0)
        return nullptr;
    const auto root = content.parent_path();
    const bool remaster = _wcsicmp(root.filename().c_str(), L"Remaster") == 0 &&
                          _wcsicmp(root.parent_path().filename().c_str(), L"dlc") == 0;
    const auto& build = remaster ? hd_build : original_build;
    if (std::filesystem::file_size(path, error) != build.size || error) return nullptr;
    std::ifstream file(path, std::ios::binary);
    if (!file) return nullptr;
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return nullptr;
    BCRYPT_HASH_HANDLE hash{};
    bool ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    std::array<unsigned char, 32> actual{};
    if (ok) {
        std::array<unsigned char, 64 * 1024> block{};
        while (file && ok) {
            file.read(reinterpret_cast<char*>(block.data()), block.size());
            if (const auto length = file.gcount(); length > 0) {
                ok = BCryptHashData(hash, block.data(), static_cast<ULONG>(length), 0) >= 0;
            }
        }
        ok = ok && file.eof() && !file.bad() &&
             BCryptFinishHash(hash, actual.data(), static_cast<ULONG>(actual.size()), 0) >= 0;
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok && actual == build.sha256 ? &build : nullptr;
}

bool foreground_game()
{
    DWORD owner{};
    GetWindowThreadProcessId(GetForegroundWindow(), &owner);
    return owner == GetCurrentProcessId();
}

#if KAKAROT_HOT_RELOAD
kakarot::DevHost* dev_host{};
#endif

void viewport_frame(std::uintptr_t viewport, float seconds)
{
    original_tick(viewport, seconds);
    if (GetModuleHandleW(L"UE4SS.dll")) return;
    if (kakarot::read<std::uintptr_t>(viewport) != image_base + active_build->viewport_vtable_rva)
        return;
    const auto thread = GetCurrentThreadId();
    DWORD unbound{};
    game_thread.compare_exchange_strong(unbound, thread);
    if (thread != game_thread.load() || core_failed || !hook_ready.load(std::memory_order_acquire))
        return;
#if KAKAROT_HOT_RELOAD
    if (!dev_host) dev_host = new kakarot::DevHost(mod_root, log_path, core_host, diagnostic);
    const auto frame = dev_host->frame(viewport, foreground_game());
#else
    if (!core_started) {
        core_started = true;
        if (!KakCoreStart(&core_host)) {
            diagnostic("Native core could not start. Reader dispatch is disabled.");
            core_failed = true;
            return;
        }
    }
    const auto frame = KakCoreFrame(viewport, foreground_game());
    if (frame == kakarot::core_abi::Frame::Stopped) core_failed = true;
#endif
    if (!ready_signaled && frame == kakarot::core_abi::Frame::Ready) {
        ready_signaled = true;
        signal_ready();
    }
}

DWORD WINAPI initialize(void*)
{
    try {
        const auto executable = module_path(nullptr);
        active_build = executable.empty() ? nullptr : identify_executable(executable);
        if (!active_build) {
            diagnostic("Executable does not match a supported Steam x64 build.");
            return 0;
        }
        if (GetModuleHandleW(L"UE4SS.dll") ||
            std::filesystem::exists(executable.parent_path() / "dwmapi.dll")) {
            diagnostic("A game-local proxy or the legacy runtime is active.");
            return 0;
        }
        image_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(25);
        const auto& build = *active_build;
        while (std::chrono::steady_clock::now() < deadline) {
            if (GetModuleHandleW(L"UE4SS.dll")) return 0;
            if (kakarot::read<std::array<std::uint8_t, 19>>(
                    image_base + build.tick_rva) == build.tick_signature &&
                (build.edition == kakarot::Edition::Hd ||
                 kakarot::read<std::array<std::uint8_t, name_signature.size()>>(
                     image_base + 0x1ebaac0) == name_signature)) {
                auto* address = reinterpret_cast<void*>(image_base + build.tick_rva);
                if (MH_Initialize() != MH_OK) {
                    diagnostic("Native hook library could not initialize.");
                    return 0;
                }
                void* trampoline{};
                if (MH_CreateHook(address, reinterpret_cast<void*>(&viewport_frame), &trampoline) != MH_OK) {
                    diagnostic("Viewport hook could not be prepared.");
                    return 0;
                }
                original_tick = reinterpret_cast<ViewportTick>(trampoline);
                mod_root_text = mod_root.wstring();
                log_path_text = log_path.wstring();
                user_data_text = user_data.wstring();
                core_host = {kakarot::core_abi::version, image_base,
                             build.edition == kakarot::Edition::Hd ? 1u : 0u,
                             mod_root_text.c_str(), log_path_text.c_str(), user_data_text.c_str()};
                hook_ready.store(true, std::memory_order_release);
                if (MH_EnableHook(address) != MH_OK) {
                    hook_ready.store(false, std::memory_order_release);
                    diagnostic("Viewport hook could not be activated.");
                    return 0;
                }
                diagnostic(std::string("Supported ") + build.label +
                           " executable and viewport hook verified.");
                return 0;
            }
            Sleep(100);
        }
        diagnostic(std::string("Timed out waiting for loaded code in ") + build.label + ".");
    } catch (const std::exception& exception) {
        diagnostic(exception.what());
    }
    return 0;
}
}

extern "C" __declspec(dllexport) unsigned KakarotAccessNativeRuntime()
{
    return 1;
}

extern "C" __declspec(dllexport) void ReloadedStart()
{
    if (started.exchange(true)) return;
    HMODULE module{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN |
                            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&ReloadedStart), &module))
        return;
    const auto file = module_path(module);
    if (file.empty()) return;
    mod_root = file.parent_path();
    const auto loader = mod_root.parent_path().parent_path();
    const auto package = _wcsicmp(loader.filename().c_str(), L"Reloaded-II") == 0
        ? loader.parent_path() : mod_root;
    log_path = package / "Logs" / "KakarotAccess.Reloaded.log";
    user_data = package / "UserData";
    std::error_code path_error;
    std::filesystem::create_directories(log_path.parent_path(), path_error);
    if (path_error) return;
    std::filesystem::create_directories(user_data, path_error);
    if (path_error) {
        diagnostic("Could not prepare the user-data directory.");
        return;
    }
    const HANDLE worker = CreateThread(nullptr, 0, initialize, nullptr, 0, nullptr);
    if (worker) CloseHandle(worker);
    else diagnostic("Could not start native initialization.");
}
