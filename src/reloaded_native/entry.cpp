#include "native/runtime.h"
#include "launch_protocol.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <MinHook.h>

#include <atomic>
#include <algorithm>
#include <cstring>
#include <memory>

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
bool failed{};
// A fault that escapes every reader guard pauses the whole frame and retries,
// waiting longer each time, instead of silencing the mod for the session.
struct FrameBackoff
{
    unsigned faults{};
    std::chrono::steady_clock::time_point retry{};
};
FrameBackoff backoff;
std::filesystem::path mod_root;
std::filesystem::path log_path;
std::filesystem::path user_data;
// Reloaded keeps the mod loaded until process exit. Reader-owned handles
// must never run finalizers under the DLL loader lock.
std::atomic<kakarot::Unreal421*> engine_host{};
kakarot::native::Runtime* runtime{};
constexpr auto runtime_label = "Native accessibility runtime";

using Clock = std::chrono::steady_clock;
struct FrameTiming
{
    Clock::time_point started = Clock::now();
    unsigned frames{};
    double index_peak_ms{};
    double reader_peak_ms{};

    void sample(Clock::time_point before_index, Clock::time_point after_index,
                Clock::time_point before_reader,
                Clock::time_point after_reader)
    {
        using Milliseconds = std::chrono::duration<double, std::milli>;
        index_peak_ms = std::max(index_peak_ms, Milliseconds(after_index - before_index).count());
        reader_peak_ms = std::max(reader_peak_ms, Milliseconds(after_reader - before_reader).count());
        ++frames;
        if (after_reader - started < std::chrono::seconds(30)) return;
        runtime->log("[KakarotAccess.Reloaded] native frame work: frames=" +
                     std::to_string(frames) + " index max=" + std::to_string(index_peak_ms) +
                     "ms readers max=" + std::to_string(reader_peak_ms) +
                     "ms cumulative speech calls=" + std::to_string(runtime->speech_calls()));
        started = after_reader;
        frames = 0;
        index_peak_ms = reader_peak_ms = 0;
    }
};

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

void viewport_frame(std::uintptr_t viewport, float seconds)
{
    original_tick(viewport, seconds);
    if (GetModuleHandleW(L"UE4SS.dll")) return;
    if (kakarot::read<std::uintptr_t>(viewport) != image_base + active_build->viewport_vtable_rva)
        return;
    const auto thread = GetCurrentThreadId();
    DWORD unbound{};
    game_thread.compare_exchange_strong(unbound, thread);
    if (thread != game_thread.load() || failed) return;
    if (backoff.faults && Clock::now() < backoff.retry) return;
    const auto frame_fault = [](std::string_view what) {
        using namespace std::chrono_literals;
        ++backoff.faults;
        const auto shift = std::min(backoff.faults - 1, 6u);
        backoff.retry = Clock::now() + std::min<Clock::duration>(500ms * (1u << shift), 30s);
        if (runtime) runtime->report_frame_fault(what, backoff.faults);
        else diagnostic(std::string("Native reader error before startup: ") + std::string(what));
    };
    try {
        auto* engine = engine_host.load(std::memory_order_acquire);
        if (!engine || !engine->ready()) return;
        const auto before_index = Clock::now();
        engine->set_viewport(viewport);
        engine->index_slice();
        const auto after_index = Clock::now();
        if (!runtime) {
            using Milliseconds = std::chrono::duration<double, std::milli>;
            static const auto first_index = before_index;
            static double warmup_peak_ms{};
            warmup_peak_ms = std::max(warmup_peak_ms, Milliseconds(after_index - before_index).count());
            if (!engine->initial_index_complete()) return;
            runtime = new kakarot::native::Runtime(*engine, mod_root, log_path, user_data);
            if (!runtime->start()) {
                diagnostic(std::string(runtime_label) + " startup failed. Reader dispatch is disabled.");
                failed = true;
                return;
            }
            diagnostic(std::string(runtime_label) + " started on the game viewport thread. Index warmup " +
                       std::to_string(Milliseconds(after_index - first_index).count()) +
                       "ms elapsed, " + std::to_string(warmup_peak_ms) + "ms max per frame; reader startup " +
                       std::to_string(Milliseconds(Clock::now() - after_index).count()) + "ms.");
        }
        const auto before_reader = Clock::now();
        runtime->frame(foreground_game());
        static bool ready_signaled{};
        if (!ready_signaled && runtime->ready()) {
            ready_signaled = true;
            signal_ready();
        }
        static FrameTiming timing;
        timing.sample(before_index, after_index, before_reader, Clock::now());
    } catch (const std::exception& exception) {
        frame_fault(exception.what());
    } catch (...) {
        frame_fault("unknown exception");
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
                auto engine = std::make_unique<kakarot::Unreal421>(image_base, build.edition);
                engine->reserve_index();
                engine_host.store(engine.get(), std::memory_order_release);
                if (MH_EnableHook(address) != MH_OK) {
                    engine_host.store(nullptr, std::memory_order_release);
                    diagnostic("Viewport hook could not be activated.");
                    return 0;
                }
                engine.release();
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
