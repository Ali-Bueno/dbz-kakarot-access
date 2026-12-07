#include "input.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <Xinput.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

namespace kakarot::native::input_detail {

bool PadCapture::begin_write(std::uint32_t& sequence) noexcept
{
    sequence = sequence_.load();
    return !(sequence & 1) && sequence_.compare_exchange_strong(sequence, sequence + 1);
}

void PadCapture::record(PadFrame frame, std::uint64_t now_ms) noexcept
{
    std::uint32_t sequence{};
    if (!begin_write(sequence)) return;
    if (seen_.load()) {
        const auto previous = static_cast<std::uint16_t>(levels_.load() >> 32);
        const auto pressed = static_cast<std::uint16_t>(frame.buttons & ~previous);
        const auto released = static_cast<std::uint16_t>(previous & ~frame.buttons);
        if (pressed || released) edges_.fetch_or(pressed | (std::uint32_t{released} << 16));
    }
    levels_.store(frame.packet | (std::uint64_t{frame.buttons} << 32) |
                  (std::uint64_t{frame.lt} << 48) | (std::uint64_t{frame.rt} << 56));
    sticks_.store(std::bit_cast<std::uint64_t>(std::array{frame.lx, frame.ly, frame.rx, frame.ry}));
    seen_.store(now_ms + 1);
    sequence_.store(sequence + 2);
}

void PadCapture::disconnect() noexcept
{
    std::uint32_t sequence{};
    if (!begin_write(sequence)) return;
    seen_.store(0);
    edges_.store(0);
    sequence_.store(sequence + 2);
}

ControllerSnapshot PadCapture::snapshot() const noexcept
{
    for (int attempt = 0; attempt < 8; ++attempt) {
        const auto sequence = sequence_.load();
        if (sequence & 1) continue;
        const auto seen = seen_.load();
        const auto levels = levels_.load();
        const auto axes = std::bit_cast<std::array<std::int16_t, 4>>(sticks_.load());
        if (sequence != sequence_.load()) continue;
        if (!seen) return {};
        const auto axis = [](std::int16_t value) {
            return std::max(-1.0f, static_cast<float>(value) / 32767.0f);
        };
        return {.connected = true,
                .buttons = static_cast<std::uint16_t>(levels >> 32),
                .lt = static_cast<std::uint8_t>(levels >> 48),
                .rt = static_cast<std::uint8_t>(levels >> 56),
                .lx = axis(axes[0]), .ly = axis(axes[1]), .rx = axis(axes[2]), .ry = axis(axes[3]),
                .packet = static_cast<std::uint32_t>(levels), .observed_at_ms = seen - 1};
    }
    return {};
}

void PadCapture::take_edges(ControllerSnapshot& frame) noexcept
{
    const auto edges = edges_.exchange(0);
    frame.pressed = frame.connected ? static_cast<std::uint16_t>(edges) : 0;
    frame.released = frame.connected ? static_cast<std::uint16_t>(edges >> 16) : 0;
}

std::uint32_t PadPacketSequence::packet(std::uint32_t physical, unsigned mode) noexcept
{
    mode &= 3;
    auto state = state_.load(std::memory_order_relaxed);
    for (int attempt = 0; attempt < 4 && (state & 3) != mode; ++attempt) {
        const auto generation = (state >> 2) + 1;
        const std::uint64_t next = (generation << 2) | mode;
        if (state_.compare_exchange_strong(state, next, std::memory_order_relaxed)) {
            state = next;
            break;
        }
    }
    return physical + static_cast<std::uint32_t>(state >> 2);
}

}

namespace kakarot::native {
namespace {

using ReadPad = DWORD (WINAPI*)(DWORD, XINPUT_STATE*);
using Peek = BOOL (WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);

constexpr DWORD primary_slot = 0;
constexpr std::uint64_t pad_cache_ms = 500;
constexpr std::uint64_t empty_slot_retry_ms = 1500;
constexpr std::uint32_t max_pad_lease_ms = 1000;
constexpr std::uint32_t max_keyboard_lease_ms = 300;

static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

PVOID volatile* find_import(HMODULE module, const char* dll, const char* function,
                           unsigned int ordinal, FARPROC resolved) noexcept
{
    // The host is an identified x64 game image. Guard the PE read so even a bad
    // table or an unavailable import leaves the controller in read-only mode.
    __try {
        if (!module) return nullptr;
        auto* base = reinterpret_cast<std::byte*>(module);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return nullptr;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT)
            return nullptr;
        const auto imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        const auto image_size = nt->OptionalHeader.SizeOfImage;
        if (!imports.VirtualAddress || imports.VirtualAddress >= image_size ||
            imports.Size > image_size - imports.VirtualAddress)
            return nullptr;
        const auto* descriptors = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress);
        for (std::size_t i = 0; i < imports.Size / sizeof(*descriptors); ++i) {
            const auto& descriptor = descriptors[i];
            if (!descriptor.Name) break;
            if (descriptor.Name >= image_size || !descriptor.FirstThunk || descriptor.FirstThunk >= image_size ||
                _stricmp(reinterpret_cast<const char*>(base + descriptor.Name), dll) != 0)
                continue;
            auto* addresses = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + descriptor.FirstThunk);
            const auto names_rva = descriptor.OriginalFirstThunk;
            const auto* names = names_rva && names_rva < image_size
                ? reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + names_rva) : nullptr;
            auto entries = (image_size - descriptor.FirstThunk) / sizeof(*addresses);
            if (names) entries = std::min(entries, (image_size - names_rva) / sizeof(*names));
            for (std::size_t j = 0; j < entries && addresses[j].u1.Function; ++j) {
                bool match{};
                if (names) {
                    const auto name = names[j].u1.AddressOfData;
                    if (IMAGE_SNAP_BY_ORDINAL64(name)) {
                        match = ordinal && IMAGE_ORDINAL64(name) == ordinal;
                    } else if (name && name < image_size) {
                        const auto* entry = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + name);
                        match = std::strcmp(reinterpret_cast<const char*>(entry->Name), function) == 0;
                    }
                } else {
                    match = resolved && addresses[j].u1.Function == reinterpret_cast<std::uintptr_t>(resolved);
                }
                if (match) return reinterpret_cast<PVOID volatile*>(&addresses[j].u1.Function);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
    return nullptr;
}

struct ImportHook {
    PVOID volatile* slot{};
    void* replacement{};
    std::atomic<void*> original{};

    void install(PVOID volatile* address, void* hook) noexcept
    {
        if (!address) return;
        auto* previous = *address;
        if (!previous || previous == hook) return;
        DWORD protection{};
        if (!VirtualProtect(const_cast<PVOID*>(address), sizeof(PVOID), PAGE_READWRITE, &protection)) return;
        // Publish the original before the pump can call through the new slot.
        original.store(previous, std::memory_order_release);
        const auto changed = InterlockedCompareExchangePointer(address, hook, previous) == previous;
        DWORD ignored{};
        VirtualProtect(const_cast<PVOID*>(address), sizeof(PVOID), protection, &ignored);
        if (changed) {
            slot = address;
            replacement = hook;
        }
    }

    void restore() noexcept
    {
        if (!slot) return;
        DWORD protection{};
        if (!VirtualProtect(const_cast<PVOID*>(slot), sizeof(PVOID), PAGE_READWRITE, &protection)) return;
        // Leave any later owner's hook intact. The original remains available
        // for an invocation that already fetched our function from the slot.
        InterlockedCompareExchangePointer(slot, original.load(std::memory_order_acquire), replacement);
        DWORD ignored{};
        VirtualProtect(const_cast<PVOID*>(slot), sizeof(PVOID), protection, &ignored);
        slot = nullptr;
    }
};

ImportHook pad_import;
ImportHook keyboard_import;
input_detail::PadCapture capture;
input_detail::PadPacketSequence delivered_packets;
std::atomic<Controller*> owner{};
std::atomic<bool> active{};
std::atomic<std::uint64_t> pad_until{};
std::atomic<std::uint64_t> keyboard_until{};
std::atomic<std::uint64_t> map_wake_until{};
std::atomic<std::uint64_t> retry_pad_at{};
HMODULE fallback_module{};
ReadPad fallback_read{};

// Unattended testing: with KAKAROT_TEST_PAD=1 the primary slot reads a
// controller from the shared section below, written by a test driver, so the
// game and the mod see the same virtual pad. Off unless the variable is set.
struct TestPad {
    std::uint32_t magic;   // 'KPAD' once the driver has written a state
    std::uint32_t packet;
    XINPUT_GAMEPAD pad;
    // Written by the mod for the driver: what the race guidance points at.
    std::uint32_t aim_sequence;
    std::uint32_t aim_target;  // 0 none, else RaceTarget + 1
    float aim_pan, aim_forward;
    float position[3], point[3];
};

TestPad* test_pad() noexcept
{
    static TestPad* const view = []() -> TestPad* {
        char value[4]{};
        if (GetEnvironmentVariableA("KAKAROT_TEST_PAD", value, sizeof value) != 1 || value[0] != '1')
            return nullptr;
        const auto mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                sizeof(TestPad), L"Local\\KakarotAccessTestPad");
        if (!mapping) return nullptr;
        return static_cast<TestPad*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(TestPad)));
    }();
    return view;
}

}

void publish_test_aim(std::uint32_t target, float pan, float forward, const float (&position)[3],
                      const float (&point)[3]) noexcept
{
    auto* pad = test_pad();
    if (!pad) return;
    pad->aim_target = target;
    pad->aim_pan = pan;
    pad->aim_forward = forward;
    for (int i = 0; i < 3; ++i) {
        pad->position[i] = position[i];
        pad->point[i] = point[i];
    }
    MemoryBarrier();
    ++pad->aim_sequence;
}

namespace {

// Development pipe (`pad` command): buttons held on top of the physical controller until a
// deadline. Packed so one atomic load gives a consistent press.
struct Injection {
    std::atomic<std::uint64_t> until{};
    std::atomic<std::uint64_t> state{}; // buttons | lt << 16 | rt << 24 | lx << 32 | ly << 48
    std::atomic<std::uint32_t> right{}; // rx | ry << 16
    std::atomic<std::uint32_t> serial{};
    // Once used, the slot stays "connected" at rest: a slot that drops back to disconnected
    // after each press makes the game pause on its controller-disconnected notice.
    std::atomic<bool> used{};
};
Injection injection;

DWORD read_pad_source(ReadPad real, DWORD index, XINPUT_STATE* state) noexcept
{
    if (index == primary_slot && state) {
        if (const auto* pad = test_pad(); pad && pad->magic == 0x4441504Bu) {
            state->dwPacketNumber = pad->packet;
            state->Gamepad = pad->pad;
            return ERROR_SUCCESS;
        }
        if (GetTickCount64() < injection.until.load(std::memory_order_acquire)) {
            auto result = real ? real(index, state) : ERROR_DEVICE_NOT_CONNECTED;
            if (result != ERROR_SUCCESS) *state = {};
            const auto packed = injection.state.load(std::memory_order_relaxed);
            auto& pad = state->Gamepad;
            pad.wButtons |= static_cast<WORD>(packed & 0xffff);
            pad.bLeftTrigger = std::max(pad.bLeftTrigger, static_cast<BYTE>((packed >> 16) & 0xff));
            pad.bRightTrigger = std::max(pad.bRightTrigger, static_cast<BYTE>((packed >> 24) & 0xff));
            if (const auto x = static_cast<SHORT>((packed >> 32) & 0xffff)) pad.sThumbLX = x;
            if (const auto y = static_cast<SHORT>((packed >> 48) & 0xffff)) pad.sThumbLY = y;
            const auto right = injection.right.load(std::memory_order_relaxed);
            if (const auto x = static_cast<SHORT>(right & 0xffff)) pad.sThumbRX = x;
            if (const auto y = static_cast<SHORT>(right >> 16)) pad.sThumbRY = y;
            state->dwPacketNumber += injection.serial.load(std::memory_order_relaxed);
            return ERROR_SUCCESS;
        }
        if (injection.used.load(std::memory_order_acquire)) {
            const auto result = real ? real(index, state) : ERROR_DEVICE_NOT_CONNECTED;
            if (result == ERROR_SUCCESS) return result;
            *state = {};
            state->dwPacketNumber = injection.serial.load(std::memory_order_relaxed);
            return ERROR_SUCCESS;
        }
    }
    return real ? real(index, state) : ERROR_DEVICE_NOT_CONNECTED;
}

bool game_owns_foreground() noexcept
{
    DWORD process{};
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

bool lease_live(std::atomic<std::uint64_t>& until, std::uint64_t now) noexcept
{
    auto deadline = until.load(std::memory_order_relaxed);
    if (now >= deadline) return false;
    if (game_owns_foreground()) return true;
    // The pump can see focus loss while viewport dispatch is suspended. A
    // lease released here must not turn itself back on when the game resumes.
    until.compare_exchange_strong(deadline, 0, std::memory_order_relaxed);
    return false;
}

void record_pad(const XINPUT_STATE& state, std::uint64_t now) noexcept
{
    const auto& pad = state.Gamepad;
    capture.record({state.dwPacketNumber, pad.wButtons, pad.bLeftTrigger, pad.bRightTrigger,
                    pad.sThumbLX, pad.sThumbLY, pad.sThumbRX, pad.sThumbRY}, now);
    retry_pad_at.store(0, std::memory_order_relaxed);
}

DWORD WINAPI read_game_pad(DWORD index, XINPUT_STATE* state)
{
    const auto original = reinterpret_cast<ReadPad>(pad_import.original.load(std::memory_order_acquire));
    if (!original) return ERROR_DEVICE_NOT_CONNECTED;
    const auto result = read_pad_source(original, index, state);
    if (index != primary_slot || !active.load(std::memory_order_acquire)) return result;
    if (result != ERROR_SUCCESS || !state) {
        capture.disconnect();
        pad_until.store(0, std::memory_order_relaxed);
        map_wake_until.store(0, std::memory_order_relaxed);
        return result;
    }
    const auto now = GetTickCount64();
    record_pad(*state, now);
    unsigned mode = 0;
    if (lease_live(pad_until, now)) {
        state->Gamepad = {};
        mode = 1;
    } else if (lease_live(map_wake_until, now)) {
        auto& pad = state->Gamepad;
        if (!pad.wButtons && pad.bLeftTrigger < 30 && pad.bRightTrigger < 30 &&
            std::abs(int(pad.sThumbLX)) < XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE &&
            std::abs(int(pad.sThumbLY)) < XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) {
            pad.sThumbLX = 16'384;
            mode = 2;
        } else {
            map_wake_until.store(0, std::memory_order_relaxed);
        }
    }
    state->dwPacketNumber = delivered_packets.packet(state->dwPacketNumber, mode);
    return result;
}

bool suppressible_key(const MSG& message) noexcept
{
    // Key releases stay visible even if the game saw the matching press just
    // before the modal opened. The system quit shortcut stays visible too.
    return message.message >= WM_KEYFIRST && message.message <= WM_UNICHAR &&
           message.message != WM_KEYUP && message.message != WM_SYSKEYUP && message.wParam != VK_F4;
}

BOOL WINAPI read_game_message(LPMSG message, HWND window, UINT first, UINT last, UINT flags)
{
    const auto original = reinterpret_cast<Peek>(keyboard_import.original.load(std::memory_order_acquire));
    if (!original) return FALSE;
    for (int attempt = 0; attempt < 64; ++attempt) {
        const auto got = original(message, window, first, last, flags);
        if (!got || !message || !suppressible_key(*message) ||
            !active.load(std::memory_order_acquire) || !lease_live(keyboard_until, GetTickCount64()))
            return got;
        if (flags & PM_REMOVE) continue;
        // Remove a filtered peek so a burst of modal input cannot reach the
        // game later. A quit message can bypass PeekMessage's message range.
        MSG removed{};
        auto target = message->hwnd ? message->hwnd : reinterpret_cast<HWND>(-1);
        if (!original(&removed, target, message->message, message->message, flags | PM_REMOVE))
            continue;
        if (removed.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(removed.wParam));
            *message = removed;
            return TRUE;
        }
        if (!suppressible_key(removed)) {
            *message = removed;
            return TRUE;
        }
    }
    return FALSE;
}

void load_read_only_pad() noexcept
{
    constexpr const wchar_t* libraries[] = {L"XInput1_3.dll", L"XInput1_4.dll", L"XInput9_1_0.dll"};
    for (const auto* library : libraries) {
        auto module = LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) continue;
        if (auto* read = GetProcAddress(module, "XInputGetState")) {
            fallback_module = module;
            fallback_read = reinterpret_cast<ReadPad>(read);
            return;
        }
        FreeLibrary(module);
    }
}

void set_lease(std::atomic<std::uint64_t>& lease, std::uint32_t duration, std::uint32_t limit) noexcept
{
    lease.store(duration ? GetTickCount64() + std::min(duration, limit) : 0, std::memory_order_relaxed);
}

}

Controller::~Controller()
{
    stop();
}

bool Controller::start() noexcept
{
    if (started_) return true;
    Controller* free{};
    if (!owner.compare_exchange_strong(free, this)) return false;
    started_ = true;
    release_controls();
    capture.disconnect();
    retry_pad_at.store(0, std::memory_order_relaxed);

    HMODULE self{};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&read_game_pad), &self)) {
        const auto exe = GetModuleHandleW(nullptr);
        const auto xinput = GetModuleHandleW(L"XInput1_3.dll");
        const auto named = xinput ? GetProcAddress(xinput, "XInputGetState") : nullptr;
        // Both supported shipping images import this function as ordinal 2.
        const auto ordinal = named && GetProcAddress(xinput, MAKEINTRESOURCEA(2)) == named ? 2u : 0u;
        pad_import.install(find_import(exe, "XInput1_3.dll", "XInputGetState", ordinal, named),
                           reinterpret_cast<void*>(&read_game_pad));
        const auto user32 = GetModuleHandleW(L"USER32.dll");
        const auto peek = user32 ? GetProcAddress(user32, "PeekMessageW") : nullptr;
        keyboard_import.install(find_import(exe, "USER32.dll", "PeekMessageW", 0, peek),
                                reinterpret_cast<void*>(&read_game_message));
    }
    if (!pad_hooked()) load_read_only_pad();
    if (!pad_hooked() && !keyboard_hooked() && !fallback_read) {
        stop();
        return false;
    }
    active.store(true, std::memory_order_release);
    return true;
}

void Controller::stop() noexcept
{
    if (!started_) return;
    active.store(false, std::memory_order_release);
    release_controls();
    pad_import.restore();
    keyboard_import.restore();
    capture.disconnect();
    fallback_read = nullptr;
    if (fallback_module) {
        FreeLibrary(fallback_module);
        fallback_module = nullptr;
    }
    foreground_ = false;
    started_ = false;
    owner.store(nullptr, std::memory_order_release);
}

ControllerSnapshot Controller::sample(bool foreground) noexcept
{
    if (!started_) return {};
    const auto resumed = foreground && !foreground_;
    foreground_ = foreground;
    ControllerSnapshot frame{};
    if (!foreground) {
        release_controls();
        capture.take_edges(frame);
        return frame;
    }
    const auto now = GetTickCount64();
    if (pad_hooked()) frame = capture.snapshot();
    if (!frame.connected || (now >= frame.observed_at_ms && now - frame.observed_at_ms > pad_cache_ms)) {
        frame = {};
        if (now >= retry_pad_at.load(std::memory_order_relaxed)) {
            const auto read = pad_hooked()
                ? reinterpret_cast<ReadPad>(pad_import.original.load(std::memory_order_acquire)) : fallback_read;
            XINPUT_STATE state{};
            if ((read || test_pad()) && read_pad_source(read, primary_slot, &state) == ERROR_SUCCESS) {
                record_pad(state, GetTickCount64());
                frame = capture.snapshot();
            } else if (read) {
                capture.disconnect();
                pad_until.store(0, std::memory_order_relaxed);
                retry_pad_at.store(now + empty_slot_retry_ms, std::memory_order_relaxed);
            }
        }
    }
    capture.take_edges(frame);
    if (resumed) frame.pressed = frame.released = 0;
    return frame;
}

bool Controller::pad_hooked() const noexcept
{
    return started_ && pad_import.slot;
}

bool Controller::keyboard_hooked() const noexcept
{
    return started_ && keyboard_import.slot;
}

bool Controller::block_pad(std::uint32_t milliseconds) noexcept
{
    if (!pad_hooked()) return false;
    if (!foreground_) milliseconds = 0;
    set_lease(pad_until, milliseconds, max_pad_lease_ms);
    return milliseconds != 0;
}

bool Controller::block_keyboard(std::uint32_t milliseconds) noexcept
{
    if (!keyboard_hooked()) return false;
    if (!foreground_) milliseconds = 0;
    set_lease(keyboard_until, milliseconds, max_keyboard_lease_ms);
    return milliseconds != 0;
}

void Controller::wake_world_map(std::uint32_t milliseconds) noexcept
{
    if (!pad_hooked()) return;
    set_lease(map_wake_until, foreground_ ? milliseconds : 0, 50);
}

void Controller::release_controls() noexcept
{
    if (!started_) return;
    pad_until.store(0, std::memory_order_relaxed);
    keyboard_until.store(0, std::memory_order_relaxed);
    map_wake_until.store(0, std::memory_order_relaxed);
}

bool inject_pad(std::uint16_t buttons, std::uint8_t left_trigger, std::uint8_t right_trigger,
                std::int16_t left_x, std::int16_t left_y, std::uint32_t milliseconds,
                std::int16_t right_x, std::int16_t right_y) noexcept
{
    const auto packed = std::uint64_t{buttons} | std::uint64_t{left_trigger} << 16 |
                        std::uint64_t{right_trigger} << 24 |
                        std::uint64_t{static_cast<std::uint16_t>(left_x)} << 32 |
                        std::uint64_t{static_cast<std::uint16_t>(left_y)} << 48;
    injection.state.store(packed, std::memory_order_relaxed);
    injection.right.store(std::uint32_t{static_cast<std::uint16_t>(right_x)} |
                          std::uint32_t{static_cast<std::uint16_t>(right_y)} << 16, std::memory_order_relaxed);
    injection.serial.fetch_add(1, std::memory_order_relaxed);
    injection.until.store(milliseconds ? GetTickCount64() + milliseconds : 0, std::memory_order_release);
    return !injection.used.exchange(true, std::memory_order_acq_rel);
}

}
