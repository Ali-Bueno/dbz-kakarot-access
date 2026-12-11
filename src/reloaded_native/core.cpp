#include "core_abi.h"
#include "native/runtime.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <memory>

// The core: object index, readers and speech. See core_abi.h for how the host drives it.
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto runtime_label = "Native accessibility runtime";

// A fault that escapes every reader guard pauses the whole frame and retries,
// waiting longer each time, instead of silencing the mod for the session.
struct FrameBackoff
{
    unsigned faults{};
    Clock::time_point retry{};
};

struct FrameTiming
{
    Clock::time_point started = Clock::now();
    unsigned frames{};
    double index_peak_ms{};
    double reader_peak_ms{};

    void sample(kakarot::native::Runtime& runtime, Clock::time_point before_index,
                Clock::time_point after_index, Clock::time_point before_reader,
                Clock::time_point after_reader, std::uint64_t late_serials)
    {
        using Milliseconds = std::chrono::duration<double, std::milli>;
        index_peak_ms = std::max(index_peak_ms, Milliseconds(after_index - before_index).count());
        reader_peak_ms = std::max(reader_peak_ms, Milliseconds(after_reader - before_reader).count());
        ++frames;
        if (after_reader - started < std::chrono::seconds(30)) return;
        runtime.log("[KakarotAccess.Reloaded] native frame work: frames=" +
                    std::to_string(frames) + " index max=" + std::to_string(index_peak_ms) +
                    "ms readers max=" + std::to_string(reader_peak_ms) +
                    "ms cumulative speech calls=" + std::to_string(runtime.speech_calls()) +
                    " late serials=" + std::to_string(late_serials));
        started = after_reader;
        frames = 0;
        index_peak_ms = reader_peak_ms = 0;
    }
};

struct Core
{
    std::filesystem::path mod_root;
    std::filesystem::path log_path;
    std::filesystem::path user_data;
    std::unique_ptr<kakarot::Unreal421> engine;
    std::unique_ptr<kakarot::native::Runtime> runtime;
    FrameBackoff backoff;
    FrameTiming timing;
    Clock::time_point first_index{};
    double warmup_peak_ms{};
    bool failed{};
    bool stopped{};
};
Core* core{};

void diagnostic(std::string_view message)
{
    if (!core) return;
    std::ofstream file(core->log_path, std::ios::app);
    if (file) file << "[KakarotAccess.Reloaded] " << message << '\n';
}

void frame_fault(std::string_view what)
{
    using namespace std::chrono_literals;
    auto& backoff = core->backoff;
    ++backoff.faults;
    const auto shift = std::min(backoff.faults - 1, 6u);
    backoff.retry = Clock::now() + std::min<Clock::duration>(500ms * (1u << shift), 30s);
    if (core->runtime) core->runtime->report_frame_fault(what, backoff.faults);
    else diagnostic(std::string("Native reader error before startup: ") + std::string(what));
}

std::size_t copy_reply(const std::string& text, char* reply, std::size_t capacity)
{
    if (reply && capacity) {
        const auto length = std::min(text.size(), capacity - 1);
        std::memcpy(reply, text.data(), length);
        reply[length] = '\0';
    }
    return text.size();
}
}

KAKAROT_CORE_API bool KakCoreStart(const kakarot::core_abi::Host* host)
{
    if (core || !host || host->abi != kakarot::core_abi::version) return false;
    try {
        auto state = std::make_unique<Core>();
        state->mod_root = host->mod_root;
        state->log_path = host->log_path;
        state->user_data = host->user_data;
        state->engine = std::make_unique<kakarot::Unreal421>(
            host->image_base, host->edition ? kakarot::Edition::Hd : kakarot::Edition::Original);
        state->engine->reserve_index();
        core = state.release();
        return true;
    } catch (...) {
        return false;
    }
}

KAKAROT_CORE_API int KakCoreFrame(std::uintptr_t viewport, bool foreground)
{
    using kakarot::core_abi::Frame;
    if (!core || core->failed || core->stopped) return Frame::Stopped;
    if (core->backoff.faults && Clock::now() < core->backoff.retry)
        return core->runtime && core->runtime->ready() ? Frame::Ready : Frame::Warming;
    try {
        auto& engine = *core->engine;
        if (!engine.ready()) return Frame::Warming;
        const auto before_index = Clock::now();
        engine.set_viewport(viewport);
        engine.index_slice();
        const auto after_index = Clock::now();
        if (!core->runtime) {
            using Milliseconds = std::chrono::duration<double, std::milli>;
            if (core->first_index == Clock::time_point{}) core->first_index = before_index;
            core->warmup_peak_ms = std::max(core->warmup_peak_ms,
                                            Milliseconds(after_index - before_index).count());
            if (!engine.initial_index_complete()) return Frame::Warming;
            core->runtime = std::make_unique<kakarot::native::Runtime>(
                engine, core->mod_root, core->log_path, core->user_data);
            if (!core->runtime->start()) {
                diagnostic(std::string(runtime_label) + " startup failed. Reader dispatch is disabled.");
                core->failed = true;
                return Frame::Stopped;
            }
            diagnostic(std::string(runtime_label) + " started on the game viewport thread. Index warmup " +
                       std::to_string(Milliseconds(after_index - core->first_index).count()) +
                       "ms elapsed, " + std::to_string(core->warmup_peak_ms) + "ms max per frame; reader startup " +
                       std::to_string(Milliseconds(Clock::now() - after_index).count()) + "ms.");
        }
        const auto before_reader = Clock::now();
        core->runtime->frame(foreground);
        core->timing.sample(*core->runtime, before_index, after_index, before_reader, Clock::now(),
                            core->engine->late_serials());
        return core->runtime->ready() ? Frame::Ready : Frame::Warming;
    } catch (const std::exception& exception) {
        frame_fault(exception.what());
    } catch (...) {
        frame_fault("unknown exception");
    }
    return Frame::Warming;
}

KAKAROT_CORE_API std::size_t KakCoreCommand(const char* line, char* reply, std::size_t capacity)
{
    try {
        if (!core) return copy_reply("error: core not started", reply, capacity);
        if (!core->runtime)
            return copy_reply(core->failed ? "error: runtime failed to start"
                                           : "warming: object index not complete yet",
                              reply, capacity);
        return copy_reply(core->runtime->dev_command(line ? line : ""), reply, capacity);
    } catch (const std::exception& exception) {
        return copy_reply(std::string("error: ") + exception.what(), reply, capacity);
    } catch (...) {
        return copy_reply("error: unknown exception", reply, capacity);
    }
}

KAKAROT_CORE_API void KakCoreStop()
{
    if (!core || core->stopped) return;
    core->stopped = true;
    try {
        if (core->runtime) core->runtime->stop();
        core->runtime.reset();
        core->engine.reset();
    } catch (...) {
        diagnostic("core stop raised an exception; the old core stays parked.");
    }
}
