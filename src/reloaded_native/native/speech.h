#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kakarot::native {

// PRISM_BACKEND_SUPPORTS_BRAILLE, mirrored so this header stays free of prism.h
// and <windows.h>. speech.cpp static_asserts the two agree.
inline constexpr std::uint64_t speech_feature_braille = std::uint64_t{1} << 4;

// One selected screen-reader backend. Every method runs on the speech worker
// thread; nothing here is reachable from the game thread.
class SpeechBackend {
public:
    virtual ~SpeechBackend() = default;
    virtual std::string name() const = 0;
    // PRISM feature bits, or nullopt when the loaded library cannot answer.
    virtual std::optional<std::uint64_t> features() const = 0;
    // Whether a braille entry point exists at all (older libraries have none).
    virtual bool braille_available() const = 0;
    // Each call returns a PrismError value; 0 is PRISM_OK.
    virtual int speak(const std::string& utf8, bool interrupt) = 0;
    virtual int braille(const std::string& utf8) = 0;
    virtual int stop() = 0;
    virtual int set_rate(float normalized) = 0;
    virtual int set_volume(float normalized) = 0;
    virtual int set_pitch(float normalized) = 0;
};

// Owns the screen-reader library for the worker. open(), create_best() and the
// destructor run on the worker thread, so a provider never needs its own locks
// beyond the availability flag.
class SpeechProvider {
public:
    virtual ~SpeechProvider() = default;
    // `wake` may be called from any thread to make the worker re-check
    // availability. On failure `error` names the cause for the log.
    virtual bool open(std::function<void()> wake, std::string& error) = 0;
    // Highest-priority backend that initializes right now, or nullptr.
    virtual std::unique_ptr<SpeechBackend> create_best() = 0;
    // Consumes the "availability changed" flag raised since the last call.
    virtual bool take_availability_change() = 0;
    virtual std::string describe() const = 0;
    virtual std::string error_text(int code) const = 0;
};

// Screen-reader speech for the Lua-free Reloaded port. Replaces speech.lua and
// prism_bridge.c with one native service.
//
// Threading: the public API is for the game thread. Every PRISM operation,
// including LoadLibrary, context creation and backend selection, runs on a
// worker thread that this object owns, so the viewport tick never waits on
// screen-reader IPC. The game thread only touches the policy state (pending
// requeues, protection window, recent lines) and a bounded command mailbox.
//
// Semantics preserved from speech.lua:
//   * interrupt=true cuts the reader and speaks now; interrupt=false appends to
//     the reader's own queue.
//   * An interrupt re-appends the queued lines it may have cut (at most
//     requeue_max times each, never the same text, never a no_requeue line).
//   * say_protected() marks a line important for its estimated duration;
//     protected_now() lets lower-priority readers defer.
//   * flush_pending() (world transition) forgets requeues and protection;
//     drop_requeues() (menu entry) forgets only requeues.
//   * Braille is additive and resolved per utterance from the mode
//     (auto | on | off) and the backend's advertised features. Auto fails
//     open when the library cannot answer the feature query.
//   * Foreground: set_foreground(false) drops queued speech and ignores new
//     lines until the game is foreground again. The host drives it per frame.
//
// Lifetime: start() once, shutdown() (or destroy) outside DllMain and never
// from the worker thread or a PRISM callback. A host that keeps the mod loaded
// until process exit may simply leak the object, as entry.cpp does with the
// Lua runtime.
class Speech {
public:
    enum class Status {
        Idle,       // not started
        Starting,   // worker running, library not yet usable
        NoBackend,  // library loaded, no screen reader could be initialized yet
        Ready,      // a backend is selected
        Failed,     // the library could not be loaded or initialized
        Stopped     // shutdown() completed
    };

    struct Tuning {
        // A queued line older than this when the worker reaches it is dropped:
        // the state it described is gone and a burst of stale lines after a
        // hung reader is worse than silence.
        std::chrono::milliseconds stale_after{4000};
        // Undelivered utterances kept in the mailbox. The oldest is dropped
        // first, so the newest state always survives.
        std::size_t max_queued = 64;
        // Backoff for re-trying backend selection while no reader is usable.
        std::chrono::milliseconds retry_initial{1000};
        std::chrono::milliseconds retry_max{15000};
    };

    static constexpr int requeue_max = 2;
    static constexpr std::size_t recent_max = 12;
    static constexpr std::size_t max_text_bytes = 64 * 1024;

    Speech();
    explicit Speech(Tuning tuning);
    ~Speech();
    Speech(const Speech&) = delete;
    Speech& operator=(const Speech&) = delete;

    // Launches the worker, which loads prism.dll from the absolute path given.
    // Returns false without starting when the path is not absolute, the file
    // does not exist, the service already ran, or the thread could not start.
    // Whether PRISM then initialized is reported through status(), ready()
    // and the log at `log` (append; lines are prefixed for the shared mod log).
    bool start(const std::filesystem::path& prism_dll, const std::filesystem::path& log);
    // Same, with a caller-supplied provider (tests, alternative libraries).
    bool start(std::unique_ptr<SpeechProvider> provider, const std::filesystem::path& log);

    void set_foreground(bool foreground);
    bool ready() const;
    Status status() const;
    // Current backend name ("NVDA", "SAPI", ...) or "none".
    std::string backend_name() const;

    // Text is UTF-8. Invalid sequences are removed rather than losing the whole
    // line (PRISM refuses an utterance with invalid UTF-8), embedded NULs end
    // the text, and the line is capped at max_text_bytes.
    void say(std::string text, bool interrupt = true, bool no_requeue = false);
    void say_protected(std::string text);
    bool protected_now() const;
    void release_protection();
    void drop_requeues();
    void flush_pending();
    void stop();

    // Percent 0..100, mapped onto PRISM's normalized [0, 1]; 50 is the
    // backend default. Screen-reader backends ignore these (logged once).
    void set_rate(int percent);
    void set_volume(int percent);
    void set_pitch(int percent);
    // "auto" | "on" | "off"; anything else is treated as auto.
    void set_braille(std::string_view mode);

    // Diagnostics: the last lines handed to the worker, newest first, and the
    // number of speak calls the backend has received.
    std::vector<std::string> recent(std::size_t count = recent_max) const;
    std::uint64_t calls() const;

    void shutdown();

    // Estimated seconds to speak `text`: characters (ideographs weigh three)
    // over 14 per second, plus a half-second tail, capped at six seconds.
    // Malformed UTF-8 falls back to the byte count. Same model as speech.lua.
    static double speak_seconds(std::string_view text);
    // The cleanup say() applies, exposed for tests.
    static std::string sanitize_utf8(std::string text);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
