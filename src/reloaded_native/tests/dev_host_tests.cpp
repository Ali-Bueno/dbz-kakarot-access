// Drives the development host outside the game: loads the built core from a temporary mod folder,
// answers pipe requests from another thread, and swaps the core when the file changes or on
// `reload`. The core never finds a game here, so it stays in its warm-up state.
#include "dev_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>

namespace {
int failures = 0;

void check(bool condition, const char* what, const std::string& detail = {})
{
    if (condition) return;
    ++failures;
    std::printf("FAILED: %s %s\n", what, detail.c_str());
}

void quiet(std::string_view) {}

std::string ask(const std::string& line)
{
    for (int attempt = 0; attempt < 200; ++attempt) {
        const HANDLE pipe = CreateFileW(L"\\\\.\\pipe\\KakarotAccess.Dev", GENERIC_READ | GENERIC_WRITE, 0,
                                        nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            Sleep(25);
            continue;
        }
        const auto request = line + "\n";
        DWORD count{};
        WriteFile(pipe, request.data(), static_cast<DWORD>(request.size()), &count, nullptr);
        std::string reply;
        char chunk[4096];
        while (ReadFile(pipe, chunk, sizeof chunk, &count, nullptr) && count) reply.append(chunk, count);
        CloseHandle(pipe);
        while (!reply.empty() && (reply.back() == '\n' || reply.back() == '\r')) reply.pop_back();
        return reply;
    }
    return "(no pipe)";
}
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::printf("usage: dev_host_tests <KakarotAccess.Core.dll>\n");
        return 2;
    }
    namespace fs = std::filesystem;
    const fs::path built = argv[1];
    const auto mod_root = fs::temp_directory_path() / ("kakarot-dev-host-test-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(mod_root);
    const auto core = mod_root / "KakarotAccess.Core.dll";
    fs::copy_file(built, core, fs::copy_options::overwrite_existing);

    const auto root_text = mod_root.wstring();
    const auto log_text = (mod_root / "test.log").wstring();
    const auto data_text = (mod_root / "UserData").wstring();
    const kakarot::core_abi::Host host{kakarot::core_abi::version,
                                       reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)), 0,
                                       root_text.c_str(), log_text.c_str(), data_text.c_str()};
    kakarot::DevHost dev(mod_root, mod_root / "test.log", host, quiet);

    std::atomic<bool> done{};
    std::thread game([&] {
        while (!done) {
            dev.frame(0, true);
            Sleep(5);
        }
    });

    check(ask("host").starts_with("host: core #1 running"), "first core loads", ask("host"));
    const auto status = ask("status");
    check(status.starts_with("warming"), "core answers through the game thread", status);

    // A rebuilt core lands next to the host: the host swaps it once the timestamp holds still.
    fs::copy_file(built, core, fs::copy_options::overwrite_existing);
    const auto later = fs::last_write_time(core) + std::chrono::seconds(5);
    fs::last_write_time(core, later);
    std::string swapped;
    for (int wait = 0; wait < 60 && !swapped.starts_with("host: core #2"); ++wait) {
        Sleep(100);
        swapped = ask("host");
    }
    check(swapped.starts_with("host: core #2 running"), "changed core is swapped in", swapped);

    const auto reloaded = ask("reload");
    check(reloaded.starts_with("reloaded: core #3"), "reload command swaps the core", reloaded);
    check(ask("status").starts_with("warming"), "new core answers");

    done = true;
    game.join();
    std::printf(failures ? "%d failure(s)\n" : "dev host: all checks passed\n", failures);
    return failures ? 1 : 0;
}
