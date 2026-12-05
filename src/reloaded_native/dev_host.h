#pragma once

// Development host (CMake option KAKAROT_HOT_RELOAD): loads KakarotAccess.Core.dll from a shadow
// copy, replaces it when the file next to the host changes, and serves the development pipe
// \\.\pipe\KakarotAccess.Dev. Every core call happens on the game viewport thread; the pipe
// thread only hands requests over. See reference/dev-tools.md.

#include "core_abi.h"

#include <filesystem>
#include <memory>
#include <string_view>

namespace kakarot {

class DevHost {
public:
    using Log = void (*)(std::string_view);
    DevHost(std::filesystem::path mod_root, std::filesystem::path log_path,
            const core_abi::Host& host, Log log);
    ~DevHost();
    // Game thread: serves pending requests, reloads the core when it changed, runs one frame.
    int frame(std::uintptr_t viewport, bool foreground);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
