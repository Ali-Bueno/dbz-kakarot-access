#include "dev_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace kakarot {
namespace {
using Clock = std::chrono::steady_clock;
constexpr wchar_t pipe_name[] = L"\\\\.\\pipe\\KakarotAccess.Dev";
constexpr std::size_t reply_capacity = 16u << 20;
constexpr auto answer_timeout = std::chrono::seconds(30);
constexpr auto change_poll = std::chrono::milliseconds(750);

struct Request {
    std::string line;
    std::string reply;
    bool done{};
};

std::string trim(std::string text)
{
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

bool same(const FILETIME& a, const FILETIME& b)
{
    return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime;
}
}

struct DevHost::Impl {
    std::filesystem::path source;
    std::filesystem::path shadow_dir;
    core_abi::Host host{};
    Log log{};

    HMODULE module{};
    KakCoreStartFn start{};
    KakCoreFrameFn frame{};
    KakCoreCommandFn command{};
    KakCoreStopFn stop{};
    unsigned generation{};
    FILETIME loaded_time{};
    FILETIME seen_time{};
    bool attempted{};
    Clock::time_point next_check{};

    std::mutex mutex;
    std::condition_variable answered;
    std::shared_ptr<Request> pending;
    std::string buffer;

    void say(const std::string& line) { log(std::string("dev host: ") + line); }

    bool source_time(FILETIME& time) const
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(source.c_str(), GetFileExInfoStandard, &data)) return false;
        time = data.ftLastWriteTime;
        return true;
    }

    void clear_shadows() const
    {
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(shadow_dir, error)) {
            std::error_code ignored;
            std::filesystem::remove(entry.path(), ignored); // a copy still loaded stays locked
        }
    }

    bool load()
    {
        attempted = true;
        FILETIME time{};
        if (!source_time(time)) {
            say("no " + source.filename().string() + " next to the host; waiting for one");
            return false;
        }
        std::error_code error;
        std::filesystem::create_directories(shadow_dir, error);
        ++generation;
        const auto copy = shadow_dir / (L"KakarotAccess.Core." + std::to_wstring(GetCurrentProcessId()) +
                                        L"." + std::to_wstring(generation) + L".dll");
        loaded_time = seen_time = time;
        if (!CopyFileW(source.c_str(), copy.c_str(), FALSE)) {
            say("could not shadow-copy the core (error " + std::to_string(GetLastError()) + ")");
            return false;
        }
        const HMODULE candidate = LoadLibraryExW(copy.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!candidate) {
            say("could not load the core (error " + std::to_string(GetLastError()) + ")");
            return false;
        }
        const auto resolve = [&](const char* name) { return GetProcAddress(candidate, name); };
        auto* start_fn = reinterpret_cast<KakCoreStartFn>(resolve("KakCoreStart"));
        auto* frame_fn = reinterpret_cast<KakCoreFrameFn>(resolve("KakCoreFrame"));
        auto* command_fn = reinterpret_cast<KakCoreCommandFn>(resolve("KakCoreCommand"));
        auto* stop_fn = reinterpret_cast<KakCoreStopFn>(resolve("KakCoreStop"));
        if (!start_fn || !frame_fn || !command_fn || !stop_fn) {
            FreeLibrary(candidate);
            say("the core misses an export; not loaded");
            return false;
        }
        if (!start_fn(&host)) {
            say("core #" + std::to_string(generation) + " refused to start (ABI mismatch?)");
            return false; // never started, but keep it mapped: it may have run constructors
        }
        module = candidate;
        start = start_fn;
        frame = frame_fn;
        command = command_fn;
        stop = stop_fn;
        say("core #" + std::to_string(generation) + " loaded");
        return true;
    }

    bool reload()
    {
        if (stop) stop();
        // The old module stays mapped: nothing can still be executing in it, but a stale
        // pointer somewhere in the game would crash on an unmapped page.
        module = nullptr;
        start = nullptr;
        frame = nullptr;
        command = nullptr;
        stop = nullptr;
        return load();
    }

    void watch(Clock::time_point now)
    {
        if (!attempted) {
            load();
            return;
        }
        if (now < next_check) return;
        next_check = now + change_poll;
        FILETIME time{};
        if (!source_time(time) || same(time, loaded_time)) return;
        // Reload only once the timestamp held still for one poll: the copy has finished.
        if (!same(time, seen_time)) {
            seen_time = time;
            return;
        }
        say("core changed on disk; reloading");
        reload();
    }

    std::string run(const std::string& line)
    {
        if (line == "reload") {
            return reload() ? "reloaded: core #" + std::to_string(generation) +
                                  " (readers start after the object index warms up)"
                            : "error: reload failed, see the log";
        }
        if (line == "host") {
            return "host: core #" + std::to_string(generation) + (command ? " running" : " not loaded") +
                   ", source " + source.string();
        }
        if (!command) return "error: no core loaded (deploy KakarotAccess.Core.dll, then reload)";
        if (buffer.empty()) buffer.resize(reply_capacity);
        const auto length = command(line.c_str(), buffer.data(), buffer.size());
        std::string reply(buffer.data(), std::min(length, buffer.size() - 1));
        if (length >= buffer.size()) reply += "\n[truncated]";
        return reply;
    }

    void serve()
    {
        std::shared_ptr<Request> request;
        {
            std::lock_guard lock(mutex);
            request.swap(pending);
        }
        if (!request) return;
        auto reply = run(trim(request->line));
        {
            std::lock_guard lock(mutex);
            request->reply = std::move(reply);
            request->done = true;
        }
        answered.notify_all();
    }

    std::string submit(std::string line)
    {
        auto request = std::make_shared<Request>();
        request->line = std::move(line);
        std::unique_lock lock(mutex);
        pending = request;
        if (!answered.wait_for(lock, answer_timeout, [&] { return request->done; })) {
            if (pending == request) pending.reset();
            return "error: the game thread did not answer in 30 s (loading, or the game is frozen)";
        }
        return request->reply;
    }

    void listen()
    {
        for (;;) {
            const HANDLE pipe = CreateNamedPipeW(
                pipe_name, PIPE_ACCESS_DUPLEX,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                1u << 16, 1u << 16, 0, nullptr);
            if (pipe == INVALID_HANDLE_VALUE) {
                Sleep(2000);
                continue;
            }
            if (ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
                std::string line;
                char chunk[512];
                DWORD got{};
                while (line.find('\n') == std::string::npos && line.size() < 8192 &&
                       ReadFile(pipe, chunk, sizeof chunk, &got, nullptr) && got)
                    line.append(chunk, got);
                if (const auto end = line.find('\n'); end != std::string::npos) line.resize(end);
                const auto reply = submit(std::move(line)) + "\n";
                for (std::size_t sent = 0; sent < reply.size();) {
                    DWORD wrote{};
                    const auto size = static_cast<DWORD>(std::min<std::size_t>(reply.size() - sent, 1u << 16));
                    if (!WriteFile(pipe, reply.data() + sent, size, &wrote, nullptr) || !wrote) break;
                    sent += wrote;
                }
                FlushFileBuffers(pipe);
                DisconnectNamedPipe(pipe);
            }
            CloseHandle(pipe);
        }
    }
};

DevHost::DevHost(std::filesystem::path mod_root, std::filesystem::path, const core_abi::Host& host,
                 Log log)
    : impl_(std::make_unique<Impl>())
{
    impl_->source = mod_root / "KakarotAccess.Core.dll";
    wchar_t temp[MAX_PATH + 1]{};
    const auto length = GetTempPathW(MAX_PATH + 1, temp);
    impl_->shadow_dir = std::filesystem::path(std::wstring(temp, length)) / L"KakarotAccess" / L"hot";
    impl_->host = host;
    impl_->log = log;
    impl_->clear_shadows();
    impl_->say("development host active; pipe \\\\.\\pipe\\KakarotAccess.Dev");
    std::thread([impl = impl_.get()] { impl->listen(); }).detach();
}

DevHost::~DevHost() = default;

int DevHost::frame(std::uintptr_t viewport, bool foreground)
{
    impl_->watch(Clock::now());
    impl_->serve();
    if (!impl_->frame) return core_abi::Frame::Warming;
    return impl_->frame(viewport, foreground);
}

}
