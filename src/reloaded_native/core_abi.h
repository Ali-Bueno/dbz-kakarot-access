#pragma once

// The boundary between the resident host (entry.cpp: Reloaded entry point, executable check,
// viewport hook) and the core (core.cpp: object index, readers, speech). A release build links
// both halves into KakarotAccess.Native.dll and calls these functions directly. A development
// build (CMake option KAKAROT_HOT_RELOAD) builds the core as KakarotAccess.Core.dll, which the
// host loads, and replaces while the game runs (reference/dev-tools.md).

#include <cstddef>
#include <cstdint>

namespace kakarot::core_abi {

inline constexpr std::uint32_t version = 1;

struct Host {
    std::uint32_t abi;            // core_abi::version
    std::uintptr_t image_base;
    std::uint32_t edition;        // 0 Original, 1 HD
    const wchar_t* mod_root;      // folder holding version.txt and Resources
    const wchar_t* log_path;
    const wchar_t* user_data;
};

enum Frame : int { Warming = 0, Ready = 1, Stopped = 2 };

}

#if defined(KAKAROT_CORE_DLL)
#define KAKAROT_CORE_API extern "C" __declspec(dllexport)
#else
#define KAKAROT_CORE_API extern "C"
#endif

// All four run on the game viewport thread.
KAKAROT_CORE_API bool KakCoreStart(const kakarot::core_abi::Host* host);
KAKAROT_CORE_API int KakCoreFrame(std::uintptr_t viewport, bool foreground);
// Runs one development command (reference/dev-tools.md) and writes a UTF-8 reply. Returns the
// full reply length; the reply is truncated to capacity.
KAKAROT_CORE_API std::size_t KakCoreCommand(const char* line, char* reply, std::size_t capacity);
// Releases everything the core installed (input import patches, speech worker, audio) so a new
// core can start. The module itself is never unloaded.
KAKAROT_CORE_API void KakCoreStop();

using KakCoreStartFn = decltype(&KakCoreStart);
using KakCoreFrameFn = decltype(&KakCoreFrame);
using KakCoreCommandFn = decltype(&KakCoreCommand);
using KakCoreStopFn = decltype(&KakCoreStop);
