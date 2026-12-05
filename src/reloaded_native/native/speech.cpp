#include "speech.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Only the types come from the release header; every export is resolved by
// name, so the dllimport declarations are suppressed.
#define PRISM_STATIC
#include <prism.h>
#include <objbase.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <set>
#include <system_error>
#include <thread>
#include <utility>

namespace kakarot::native {
namespace {

static_assert(speech_feature_braille == PRISM_BACKEND_SUPPORTS_BRAILLE);
// PrismLibrary::config_abi() pairs "exports prism_availability_poll_pause and
// prism_set_log_handler" with the 48-byte, version-3 PrismConfig that PRISM
// 0.17.0 through 0.18.2 share. Another header means re-checking that pairing.
static_assert(PRISM_CONFIG_VERSION == 3 && sizeof(PrismConfig) == 48,
              "re-verify the PrismConfig fingerprint in speech.cpp for this PRISM header");

using Steady = std::chrono::steady_clock;
using namespace std::chrono_literals;

// Duration model shared with speech.lua: rate calibrated on Spanish TTS at a
// normal rate, a tail so the reader does not clip the last word, and a cap so
// one long notice cannot own the reader.
constexpr double chars_per_second = 14.0;
constexpr double speech_tail_seconds = 0.5;
constexpr double speech_cap_seconds = 6.0;
constexpr int ideograph_weight = 3;
// Hiragana+Katakana, CJK Extension A, CJK Unified Ideographs, Hangul Syllables.
// A character there is a syllable, not a letter; Thai is deliberately absent.
constexpr std::array<std::pair<char32_t, char32_t>, 4> ideograph_ranges{{
    {0x3040, 0x30FF}, {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xAC00, 0xD7A3}}};

std::string utf8_path(const std::filesystem::path& path)
{
    const auto value = path.u8string();
    return std::string(value.begin(), value.end());
}

std::string hex(std::uint64_t value)
{
    std::string text = "0x";
    bool started = false;
    for (int shift = 60; shift >= 0; shift -= 4) {
        const auto digit = static_cast<unsigned>((value >> shift) & 0xF);
        if (!digit && !started && shift) continue;
        started = true;
        text += "0123456789abcdef"[digit];
    }
    return text;
}

// Length of the well-formed UTF-8 sequence at text[index], decoding it into
// `code_point`; 0 when malformed. Strict (Unicode Table 3-7): no overlongs, no
// surrogates, nothing above U+10FFFF. PRISM applies the same test and refuses
// the whole utterance when it fails, so the sink filters first.
std::size_t utf8_sequence(std::string_view text, std::size_t index, char32_t& code_point)
{
    const auto byte = [&](std::size_t offset) -> int {
        return index + offset < text.size()
            ? static_cast<unsigned char>(text[index + offset]) : -1;
    };
    const int lead = byte(0);
    if (lead < 0) return 0;
    if (lead < 0x80) {
        code_point = static_cast<char32_t>(lead);
        return 1;
    }
    std::size_t length = 0;
    int low = 0x80;
    int high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
        length = 2;
        code_point = static_cast<char32_t>(lead & 0x1F);
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        length = 3;
        code_point = static_cast<char32_t>(lead & 0x0F);
        if (lead == 0xE0) low = 0xA0;
        else if (lead == 0xED) high = 0x9F;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        length = 4;
        code_point = static_cast<char32_t>(lead & 0x07);
        if (lead == 0xF0) low = 0x90;
        else if (lead == 0xF4) high = 0x8F;
    } else {
        return 0;
    }
    for (std::size_t offset = 1; offset < length; ++offset) {
        const int next = byte(offset);
        const int min = offset == 1 ? low : 0x80;
        const int max = offset == 1 ? high : 0xBF;
        if (next < min || next > max) return 0;
        code_point = (code_point << 6) | static_cast<char32_t>(next & 0x3F);
    }
    return length;
}

bool well_formed(std::string_view text)
{
    for (std::size_t i = 0; i < text.size();) {
        char32_t code_point = 0;
        const auto length = utf8_sequence(text, i, code_point);
        if (!length) return false;
        i += length;
    }
    return true;
}

// First `limit` bytes of `text` on a character boundary, for log lines.
std::string clip(std::string_view text, std::size_t limit = 60)
{
    std::size_t end = 0;
    while (end < text.size()) {
        char32_t code_point = 0;
        const auto length = std::max<std::size_t>(utf8_sequence(text, end, code_point), 1);
        if (end + length > limit) break;
        end += length;
    }
    std::string result(text.substr(0, end));
    if (end < text.size()) result += "...";
    return result;
}

// Testing aid: KAKAROT_SPEECH_TRANSCRIPT=1 in the game's environment logs every
// delivered line, so a run can be checked without listening to it.
bool transcript_enabled()
{
    static const bool enabled = [] {
        char value[4]{};
        return GetEnvironmentVariableA("KAKAROT_SPEECH_TRANSCRIPT", value, sizeof value) == 1 &&
               value[0] == '1';
    }();
    return enabled;
}

// One process-wide sink. PRISM's logging thread may still deliver a message to
// our handler after the handler has been swapped out, so the sink never dies.
class Journal {
public:
    void open(std::filesystem::path path)
    {
        std::lock_guard lock(mutex_);
        path_ = std::move(path);
    }

    void line(std::string_view text)
    {
        std::lock_guard lock(mutex_);
        if (path_.empty()) return;
        std::ofstream file(path_, std::ios::app);
        if (file) file << "[KakarotAccess.Reloaded] speech: " << text << '\n';
    }

    // The library's own warnings are capped so a chatty backend cannot grow
    // the mod log without bound.
    bool take_library_budget()
    {
        std::lock_guard lock(mutex_);
        return library_lines_++ < 200;
    }

private:
    std::mutex mutex_;
    std::filesystem::path path_;
    unsigned library_lines_{};
};

Journal& journal()
{
    static auto* const instance = new Journal;
    return *instance;
}

enum class BrailleMode { Auto, On, Off };

const char* mode_name(BrailleMode mode)
{
    switch (mode) {
    case BrailleMode::On: return "on";
    case BrailleMode::Off: return "off";
    default: return "auto";
    }
}

struct Command {
    enum class Kind { Speak, Stop, Rate, Volume, Pitch, Braille };
    Kind kind{};
    std::string text;
    bool interrupt{};
    float value{};
    BrailleMode mode{};
    Steady::time_point queued{};
};

bool is_speech(const Command& command)
{
    return command.kind == Command::Kind::Speak;
}

// Errors after which the manual asks for the backend to be destroyed and
// re-created (an NVDA that exited, a backend in an undefined state, ...).
bool fatal_speak_error(int error)
{
    switch (error) {
    case PRISM_ERROR_NOT_INITIALIZED:
    case PRISM_ERROR_SPEAK_FAILURE:
    case PRISM_ERROR_INTERNAL:
    case PRISM_ERROR_BACKEND_NOT_AVAILABLE:
    case PRISM_ERROR_BACKEND_ENTERED_UNDEFINED_STATE:
        return true;
    default:
        return false;
    }
}

float normalized(int percent)
{
    return static_cast<float>(std::clamp(percent, 0, 100)) / 100.0f;
}

// ---- PRISM binding ---------------------------------------------------------

// RAII handle for prism.dll plus the exports the service uses. Resolution is by
// name: x64 exports are undecorated and no import library is involved.
class PrismLibrary {
public:
    static std::unique_ptr<PrismLibrary> load(const std::filesystem::path& path, std::string& error)
    {
        std::unique_ptr<PrismLibrary> library(new PrismLibrary);
        library->module_ = LoadLibraryExW(path.c_str(), nullptr,
                                          LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                              LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!library->module_) {
            error = "could not load " + utf8_path(path) + " (Win32 error " +
                    std::to_string(GetLastError()) + ")";
            return nullptr;
        }
        std::string missing;
        const auto required = [&](auto& function, const char* name) {
            if (!library->resolve(function, name)) missing += std::string(" ") + name;
        };
        required(library->init, "prism_init");
        required(library->shutdown, "prism_shutdown");
        required(library->create_best, "prism_registry_create_best");
        required(library->backend_free, "prism_backend_free");
        required(library->backend_name, "prism_backend_name");
        required(library->speak, "prism_backend_speak");
        required(library->stop, "prism_backend_stop");
        required(library->set_rate, "prism_backend_set_rate");
        required(library->set_volume, "prism_backend_set_volume");
        required(library->set_pitch, "prism_backend_set_pitch");
        // Optional: a miss turns the feature off instead of refusing the library.
        library->resolve(library->braille, "prism_backend_braille");
        library->resolve(library->get_features, "prism_backend_get_features");
        library->resolve(library->error_string, "prism_error_string");
        library->resolve(library->set_log_handler, "prism_set_log_handler");
        library->resolve(library->set_log_level, "prism_set_log_level");
        library->resolve(library->log_shutdown, "prism_log_shutdown");
        library->resolve(library->version_string, "prism_version_string");
        library->resolve(library->poll_pause, "prism_availability_poll_pause");
        if (!missing.empty()) {
            error = utf8_path(path) + " is missing required exports:" + missing;
            return nullptr;
        }
        return library;
    }

    ~PrismLibrary()
    {
        if (module_) FreeLibrary(module_);
    }
    PrismLibrary(const PrismLibrary&) = delete;
    PrismLibrary& operator=(const PrismLibrary&) = delete;

    // PrismConfig generation the loaded DLL expects. Availability polling and
    // the log handler arrived in 0.17.0 together with the version-3 struct;
    // without them the DLL is the pre-0.17 line whose config is a single byte.
    int config_abi() const { return poll_pause && set_log_handler ? 3 : 2; }

    decltype(&prism_init) init{};
    decltype(&prism_shutdown) shutdown{};
    decltype(&prism_registry_create_best) create_best{};
    decltype(&prism_backend_free) backend_free{};
    decltype(&prism_backend_name) backend_name{};
    decltype(&prism_backend_speak) speak{};
    decltype(&prism_backend_stop) stop{};
    decltype(&prism_backend_set_rate) set_rate{};
    decltype(&prism_backend_set_volume) set_volume{};
    decltype(&prism_backend_set_pitch) set_pitch{};
    decltype(&prism_backend_braille) braille{};
    decltype(&prism_backend_get_features) get_features{};
    decltype(&prism_error_string) error_string{};
    decltype(&prism_set_log_handler) set_log_handler{};
    decltype(&prism_set_log_level) set_log_level{};
    decltype(&prism_log_shutdown) log_shutdown{};
    decltype(&prism_version_string) version_string{};
    decltype(&prism_availability_poll_pause) poll_pause{};

private:
    PrismLibrary() = default;

    template<class Function>
    bool resolve(Function& function, const char* name) const
    {
        // Through void*: the Windows idiom for FARPROC, and the form GCC's
        // -Wcast-function-type accepts.
        function = reinterpret_cast<Function>(
            reinterpret_cast<void*>(GetProcAddress(module_, name)));
        return function != nullptr;
    }

    HMODULE module_{};
};

class PrismBackendHandle final : public SpeechBackend {
public:
    PrismBackendHandle(const PrismLibrary& library, PrismBackend* backend)
        : library_(library), backend_(backend) {}
    ~PrismBackendHandle() override { library_.backend_free(backend_); }

    std::string name() const override
    {
        const char* value = library_.backend_name(backend_);
        return value ? value : "";
    }
    std::optional<std::uint64_t> features() const override
    {
        if (!library_.get_features) return std::nullopt;
        return library_.get_features(backend_);
    }
    bool braille_available() const override { return library_.braille != nullptr; }
    int speak(const std::string& utf8, bool interrupt) override
    {
        return library_.speak(backend_, utf8.c_str(), interrupt);
    }
    int braille(const std::string& utf8) override
    {
        return library_.braille ? library_.braille(backend_, utf8.c_str())
                                : PRISM_ERROR_NOT_IMPLEMENTED;
    }
    int stop() override { return library_.stop(backend_); }
    int set_rate(float value) override { return library_.set_rate(backend_, value); }
    int set_volume(float value) override { return library_.set_volume(backend_, value); }
    int set_pitch(float value) override { return library_.set_pitch(backend_, value); }

private:
    const PrismLibrary& library_;
    PrismBackend* backend_;
};

class PrismProvider final : public SpeechProvider {
public:
    explicit PrismProvider(std::filesystem::path path) : path_(std::move(path)) {}
    ~PrismProvider() override { close(); }

    bool open(std::function<void()> wake, std::string& error) override
    {
        library_ = PrismLibrary::load(path_, error);
        if (!library_) return false;
        wake_ = std::move(wake);
        if (library_->set_log_handler) {
            if (library_->set_log_level) library_->set_log_level(PRISM_LOG_LEVEL_WARN);
            library_->set_log_handler(PrismLogHandler{&PrismProvider::on_log, nullptr});
            log_handler_installed_ = true;
        }
        if (library_->config_abi() == 3) {
            // Built by hand, never through prism_config_init: that function returns
            // PrismConfig BY VALUE and the struct changed size across releases
            // (one byte before 0.17.0, 48 here, 56 from 0.18.3), so a by-value call
            // against a mismatched DLL corrupts the caller's stack. Every release
            // from 0.17.0 on accepts version 3, and zero selects the default for
            // each polling field.
            PrismConfig config{};
            config.version = PRISM_CONFIG_VERSION;
            config.availability_callback = &PrismProvider::on_availability;
            config.availability_userdata = this;
            config.availability_backoff_max_ms = 8000;
            context_ = library_->init(&config);
        } else {
            // Pre-0.17 (the 0.16.7 build the mod has shipped so far): a one-byte
            // config this header cannot describe. NULL selects the defaults, and
            // the DLL has no availability polling to configure anyway.
            context_ = library_->init(nullptr);
        }
        if (!context_) {
            error = "prism_init failed (" + describe() + ")";
            return false;
        }
        return true;
    }

    std::unique_ptr<SpeechBackend> create_best() override
    {
        if (!context_) return nullptr;
        PrismBackend* backend = library_->create_best(context_);
        if (!backend) return nullptr;
        return std::make_unique<PrismBackendHandle>(*library_, backend);
    }

    bool take_availability_change() override
    {
        return availability_.exchange(false, std::memory_order_acq_rel);
    }

    std::string describe() const override
    {
        if (!library_) return "PRISM (not loaded) from " + utf8_path(path_);
        const std::string version = library_->version_string
            ? library_->version_string() : "pre-0.18 (no version export)";
        return "PRISM " + version + ", config ABI " + std::to_string(library_->config_abi()) +
               ", header " PRISM_VERSION_STRING ", from " + utf8_path(path_);
    }

    std::string error_text(int code) const override
    {
        std::string text = library_ && library_->error_string
            ? library_->error_string(static_cast<PrismError>(code)) : "PRISM error";
        return text + " (" + std::to_string(code) + ")";
    }

private:
    static void PRISM_CALL on_availability(void* userdata, PrismBackendId, const char*, bool)
    {
        // PRISM's poll thread: flag it and wake the worker, nothing else.
        auto* self = static_cast<PrismProvider*>(userdata);
        self->availability_.store(true, std::memory_order_release);
        if (self->wake_) self->wake_();
    }

    static void PRISM_CALL on_log(void*, PrismLogLevel level, const char* source,
                                  const char* message)
    {
        // PRISM's logging thread; must not call back into the library.
        if (level < PRISM_LOG_LEVEL_WARN || !journal().take_library_budget()) return;
        std::string line = level >= PRISM_LOG_LEVEL_ERROR ? "PRISM error" : "PRISM warning";
        if (source && *source) line += std::string(" [") + source + "]";
        line += ": ";
        if (message) line += message;
        journal().line(line);
    }

    void close()
    {
        if (!library_) return;
        if (log_handler_installed_) {
            library_->set_log_handler(PrismLogHandler{nullptr, nullptr});
            log_handler_installed_ = false;
        }
        if (context_) {
            // Joins the availability poller, so no callback outlives this.
            library_->shutdown(context_);
            context_ = nullptr;
        }
        // Stops the process-wide logging thread before the DLL is unmapped.
        if (library_->log_shutdown) library_->log_shutdown();
        library_.reset();
    }

    std::filesystem::path path_;
    std::unique_ptr<PrismLibrary> library_;
    PrismContext* context_{};
    std::function<void()> wake_;
    std::atomic<bool> availability_{false};
    bool log_handler_installed_{};
};

// Stops PRISM from creating a single-threaded apartment nothing pumps: it calls
// CoInitializeEx(APARTMENTTHREADED) inside prism_init and tolerates
// RPC_E_CHANGED_MODE, so the worker initializes the multithreaded apartment
// first. Backends then never depend on a message loop this thread lacks.
class ComApartment {
public:
    ComApartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment()
    {
        if (SUCCEEDED(result_)) CoUninitialize();
    }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    HRESULT result_;
};

void name_current_thread()
{
    using Setter = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    if (const auto kernel = GetModuleHandleW(L"kernel32.dll")) {
        const auto address = reinterpret_cast<void*>(GetProcAddress(kernel, "SetThreadDescription"));
        if (const auto set = reinterpret_cast<Setter>(address))
            set(GetCurrentThread(), L"KakarotAccess speech");
    }
}

}

// ---- service ---------------------------------------------------------------

struct Speech::Impl {
    using Clock = Steady;

    struct Pending {
        std::string text;
        Clock::time_point until;
        int requeues;
    };

    // Everything the worker owns; lives on its stack for the thread's lifetime.
    struct Session {
        std::unique_ptr<SpeechBackend> backend;
        std::optional<std::uint64_t> features;
        std::optional<float> rate;
        std::optional<float> volume;
        std::optional<float> pitch;
        BrailleMode mode{BrailleMode::Auto};
        bool braille_on{};
        bool retry{};
        Clock::time_point retry_at{};
        std::chrono::milliseconds retry_delay{};
        unsigned failures{};
        bool reported_no_backend{};
        int last_speak_error{};
        std::set<int> braille_errors;
        std::set<std::pair<int, int>> parameter_errors;
        unsigned stale_dropped{};
    };

    explicit Impl(Tuning settings) : tuning(normalize(settings)) {}
    ~Impl() { shutdown(); }

    static Tuning normalize(Tuning settings)
    {
        settings.stale_after = std::max(settings.stale_after, 1ms);
        settings.max_queued = std::max<std::size_t>(settings.max_queued, 1);
        settings.retry_initial = std::max(settings.retry_initial, 1ms);
        settings.retry_max = std::max(settings.retry_max, settings.retry_initial);
        return settings;
    }

    static Clock::duration estimate(std::string_view text)
    {
        return std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(speak_seconds(text)));
    }

    bool accepting() const
    {
        const auto current = status.load(std::memory_order_acquire);
        return current == Status::Starting || current == Status::NoBackend ||
               current == Status::Ready;
    }

    bool launch(std::unique_ptr<SpeechProvider> candidate, const std::filesystem::path& log)
    {
        if (launched || !candidate) return false;
        launched = true;
        journal().open(log);
        provider = std::move(candidate);
        status.store(Status::Starting, std::memory_order_release);
        try {
            worker = std::thread([this] { run(); });
        } catch (const std::system_error& error) {
            provider.reset();
            status.store(Status::Failed, std::memory_order_release);
            journal().line(std::string("worker thread could not start: ") + error.what());
            return false;
        }
        return true;
    }

    void remember(const std::string& text)
    {
        recent_lines[recent_count % recent_max] = text;
        ++recent_count;
    }

    void set_name(std::string name)
    {
        std::lock_guard lock(name_mutex);
        backend_name = std::move(name);
    }

    // Mailbox: game thread pushes, worker pops. `purge` discards undelivered
    // utterances first (an interrupt or a stop would silence them anyway).
    void enqueue(Command command, bool purge)
    {
        {
            std::lock_guard lock(mailbox_mutex);
            if (closed) return;
            if (purge) purge_speech_locked();
            if (is_speech(command)) {
                while (queued_speech >= tuning.max_queued) {
                    const auto oldest = std::find_if(commands.begin(), commands.end(), is_speech);
                    if (oldest == commands.end()) break;
                    commands.erase(oldest);
                    --queued_speech;
                    overflow_dropped.fetch_add(1, std::memory_order_relaxed);
                }
                ++queued_speech;
            }
            commands.push_back(std::move(command));
        }
        mailbox_cv.notify_one();
    }

    void purge_speech_locked()
    {
        std::erase_if(commands, is_speech);
        queued_speech = 0;
    }

    bool stale(const Command& command, Clock::time_point now) const
    {
        return now - command.queued > tuning.stale_after;
    }

    void run()
    {
        name_current_thread();
        ComApartment com;
        Session session;
        session.retry_delay = tuning.retry_initial;
        try {
            std::string error;
            const bool opened = provider->open(
                [this] {
                    poke.store(true, std::memory_order_release);
                    mailbox_cv.notify_all();
                },
                error);
            if (!opened) {
                journal().line("unavailable: " + error);
                status.store(Status::Failed, std::memory_order_release);
            } else {
                journal().line("loaded " + provider->describe());
                select(session, false);
                loop(session);
            }
        } catch (const std::exception& error) {
            journal().line(std::string("worker stopped: ") + error.what());
            status.store(Status::Failed, std::memory_order_release);
        } catch (...) {
            journal().line("worker stopped: unknown error");
            status.store(Status::Failed, std::memory_order_release);
        }
        if (session.backend) {
            session.backend->stop();
            session.backend.reset();
        }
        provider.reset();
        set_name({});
    }

    void loop(Session& session)
    {
        for (;;) {
            std::optional<Command> command;
            {
                std::unique_lock lock(mailbox_mutex);
                const auto now = Clock::now();
                // Backstop for a lost availability wakeup; otherwise sleep until
                // the next retry or until the waiting line goes stale.
                Clock::duration timeout = 2000ms;
                if (!session.backend || session.retry) timeout = std::min(timeout, session.retry_at - now);
                if (!session.backend && !commands.empty() && is_speech(commands.front()))
                    timeout = std::min(timeout, commands.front().queued + tuning.stale_after - now);
                timeout = std::max<Clock::duration>(timeout, 1ms);
                const auto deliverable = [&] {
                    if (closed || poke.load(std::memory_order_acquire)) return true;
                    if (commands.empty()) return false;
                    const auto& front = commands.front();
                    return session.backend != nullptr || !is_speech(front) || stale(front, Clock::now());
                };
                mailbox_cv.wait_for(lock, timeout, deliverable);
                if (closed) return;
                poke.store(false, std::memory_order_release);
                if (!commands.empty()) {
                    const auto& front = commands.front();
                    // A line waits for a backend; everything else is handled now.
                    if (session.backend || !is_speech(front) || stale(front, Clock::now())) {
                        command = std::move(commands.front());
                        commands.pop_front();
                        if (is_speech(*command)) --queued_speech;
                    }
                }
            }
            if (const auto dropped = overflow_dropped.exchange(0, std::memory_order_relaxed))
                journal().line(std::to_string(dropped) + " queued line(s) dropped: mailbox full");
            const auto now = Clock::now();
            if (provider->take_availability_change()) select(session, false);
            else if ((session.retry || !session.backend) && now >= session.retry_at)
                select(session, session.retry);
            if (command) execute(session, *command);
        }
    }

    // Picks the best backend available now. `force` replaces the current one
    // even when the same reader wins again (it is being re-created after an
    // error); otherwise a same-name winner is discarded and the current kept.
    bool select(Session& session, bool force)
    {
        auto replacement = provider->create_best();
        const auto now = Clock::now();
        if (!replacement) {
            if (session.backend && !force) return false;
            if (session.backend) {
                session.backend->stop();
                session.backend.reset();
                session.features.reset();
            }
            set_name({});
            status.store(Status::NoBackend, std::memory_order_release);
            if (!session.reported_no_backend) {
                journal().line("no usable screen reader yet; retrying");
                session.reported_no_backend = true;
            }
            session.retry = false;
            session.retry_at = now + session.retry_delay;
            session.retry_delay = std::min(session.retry_delay * 2, tuning.retry_max);
            return false;
        }
        const auto name = replacement->name();
        if (session.backend && !force && name == session.backend->name()) return false;
        if (session.backend) session.backend->stop();
        session.backend = std::move(replacement);
        session.features = session.backend->features();
        session.retry = false;
        session.failures = 0;
        session.retry_delay = tuning.retry_initial;
        session.reported_no_backend = false;
        session.last_speak_error = 0;
        session.braille_errors.clear();
        session.parameter_errors.clear();
        set_name(name);
        status.store(Status::Ready, std::memory_order_release);
        journal().line("backend: " + (name.empty() ? std::string("(unnamed)") : name) +
                       (session.features ? ", features " + hex(*session.features)
                                         : std::string(", features unknown")) +
                       (force ? " (re-created after an error)" : ""));
        apply_parameter(session, Command::Kind::Rate);
        apply_parameter(session, Command::Kind::Volume);
        apply_parameter(session, Command::Kind::Pitch);
        resolve_braille(session);
        return true;
    }

    void apply_parameter(Session& session, Command::Kind kind)
    {
        if (!session.backend) return;
        const char* label = "rate";
        std::optional<float> value = session.rate;
        int error = PRISM_OK;
        switch (kind) {
        case Command::Kind::Volume:
            label = "volume";
            value = session.volume;
            if (value) error = session.backend->set_volume(*value);
            break;
        case Command::Kind::Pitch:
            label = "pitch";
            value = session.pitch;
            if (value) error = session.backend->set_pitch(*value);
            break;
        default:
            if (value) error = session.backend->set_rate(*value);
            break;
        }
        if (!value || error == PRISM_OK) return;
        if (session.parameter_errors.insert({static_cast<int>(kind), error}).second)
            journal().line(std::string(label) + " not applied by " + session.backend->name() +
                           ": " + provider->error_text(error));
    }

    // Braille is a worker-side, per-utterance decision: the mode arrives from
    // the game thread while the features it depends on belong to whichever
    // backend is current. Auto fails OPEN when the library cannot answer.
    void resolve_braille(Session& session)
    {
        bool on = false;
        if (session.backend && session.mode != BrailleMode::Off &&
            session.backend->braille_available()) {
            on = session.mode == BrailleMode::On || !session.features ||
                 (*session.features & speech_feature_braille) != 0;
        }
        session.braille_on = on;
        journal().line(std::string("braille output ") + (on ? "ON" : "off") + " (mode=" +
                       mode_name(session.mode) + ", backend=" +
                       (session.backend ? session.backend->name() : std::string("none")) + ")");
    }

    void execute(Session& session, Command& command)
    {
        switch (command.kind) {
        case Command::Kind::Speak:
            deliver(session, command);
            return;
        case Command::Kind::Stop:
            if (session.backend) session.backend->stop();
            return;
        case Command::Kind::Rate:
            session.rate = command.value;
            apply_parameter(session, command.kind);
            return;
        case Command::Kind::Volume:
            session.volume = command.value;
            apply_parameter(session, command.kind);
            return;
        case Command::Kind::Pitch:
            session.pitch = command.value;
            apply_parameter(session, command.kind);
            return;
        case Command::Kind::Braille:
            session.mode = command.mode;
            resolve_braille(session);
            return;
        }
    }

    void deliver(Session& session, Command& command)
    {
        const auto now = Clock::now();
        if (!foreground.load(std::memory_order_acquire)) return;
        if (stale(command, now)) {
            if (session.stale_dropped++ % 25 == 0) {
                const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - command.queued);
                journal().line("dropped a stale line after " + std::to_string(waited.count()) +
                               " ms: " + clip(command.text));
            }
            return;
        }
        if (!session.backend) return;
        const int error = session.backend->speak(command.text, command.interrupt);
        calls.fetch_add(1, std::memory_order_relaxed);
        if (transcript_enabled())
            journal().line(std::string(command.interrupt ? "said! " : "said  ") + command.text.substr(0, 1000));
        if (error != PRISM_OK) {
            if (error != session.last_speak_error)
                journal().line("speak failed: " + provider->error_text(error));
            session.last_speak_error = error;
            if (fatal_speak_error(error)) {
                // First failure re-creates at once (the reader may be gone and a
                // fallback waiting); repeats back off so a dead reader cannot
                // make every line a probe.
                session.retry = true;
                session.retry_at = now + (session.failures ? session.retry_delay : 0ms);
                ++session.failures;
                session.retry_delay = std::min(session.retry_delay * 2, tuning.retry_max);
            }
        } else {
            session.last_speak_error = 0;
            session.failures = 0;
            session.retry_delay = tuning.retry_initial;
        }
        // Additive and separately guarded: a braille display going away must
        // never cost the player their speech.
        if (session.braille_on) {
            const int braille_error = session.backend->braille(command.text);
            if (braille_error != PRISM_OK && session.braille_errors.insert(braille_error).second)
                journal().line("braille failed: " + provider->error_text(braille_error));
        }
    }

    void shutdown()
    {
        // Joining ourselves is impossible; a callback that reaches here is a
        // host bug, and leaving the worker alive beats a deadlock.
        if (worker.joinable() && worker.get_id() == std::this_thread::get_id()) return;
        {
            std::lock_guard lock(mailbox_mutex);
            closed = true;
            commands.clear();
            queued_speech = 0;
        }
        mailbox_cv.notify_all();
        if (worker.joinable()) worker.join();
        if (launched) status.store(Status::Stopped, std::memory_order_release);
    }

    Tuning tuning;
    std::atomic<Status> status{Status::Idle};
    std::atomic<bool> foreground{true};
    std::atomic<Clock::rep> protect_until{0};
    std::atomic<std::uint64_t> calls{0};
    std::atomic<unsigned> overflow_dropped{0};

    mutable std::mutex policy_mutex;
    std::vector<Pending> pending;
    std::array<std::string, recent_max> recent_lines;
    std::size_t recent_count{};

    mutable std::mutex name_mutex;
    std::string backend_name;

    std::mutex mailbox_mutex;
    std::condition_variable mailbox_cv;
    std::deque<Command> commands;
    std::size_t queued_speech{};
    bool closed{};
    std::atomic<bool> poke{false};

    std::unique_ptr<SpeechProvider> provider;
    std::thread worker;
    bool launched{};
};

Speech::Speech() : Speech(Tuning{}) {}

Speech::Speech(Tuning tuning) : impl_(std::make_unique<Impl>(tuning)) {}

Speech::~Speech() = default;

bool Speech::start(const std::filesystem::path& prism_dll, const std::filesystem::path& log)
{
    if (impl_->launched) return false;
    journal().open(log);
    if (!prism_dll.is_absolute()) {
        journal().line("refused a relative library path: " + utf8_path(prism_dll));
        return false;
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(prism_dll, error)) {
        journal().line("library not found: " + utf8_path(prism_dll));
        return false;
    }
    return impl_->launch(std::make_unique<PrismProvider>(prism_dll), log);
}

bool Speech::start(std::unique_ptr<SpeechProvider> provider, const std::filesystem::path& log)
{
    return impl_->launch(std::move(provider), log);
}

void Speech::set_foreground(bool foreground)
{
    auto& state = *impl_;
    const bool was = state.foreground.exchange(foreground, std::memory_order_acq_rel);
    if (!was || foreground) return;
    // Alt-tabbed away: nothing queued describes anything the player can act on.
    {
        std::lock_guard lock(state.mailbox_mutex);
        state.purge_speech_locked();
    }
    std::lock_guard lock(state.policy_mutex);
    state.pending.clear();
}

bool Speech::ready() const
{
    return impl_->status.load(std::memory_order_acquire) == Status::Ready;
}

Speech::Status Speech::status() const
{
    return impl_->status.load(std::memory_order_acquire);
}

std::string Speech::backend_name() const
{
    std::lock_guard lock(impl_->name_mutex);
    return impl_->backend_name.empty() ? std::string("none") : impl_->backend_name;
}

void Speech::say(std::string text, bool interrupt, bool no_requeue)
{
    auto& state = *impl_;
    if (!state.accepting()) return;
    text = sanitize_utf8(std::move(text));
    if (text.empty() || !state.foreground.load(std::memory_order_acquire)) return;
    const auto now = Impl::Clock::now();
    const auto duration = Impl::estimate(text);
    std::lock_guard lock(state.policy_mutex);
    state.remember(text);
    if (!interrupt) {
        state.enqueue({Command::Kind::Speak, text, false, 0.0f, {}, now}, false);
        if (!no_requeue) state.pending.push_back({std::move(text), now + duration, 0});
        return;
    }
    // The interrupt clears the reader's whole queue. Queued lines that may not
    // have finished are re-appended behind it, so a pickup toast survives a
    // subtitle landing at the same moment and speaks in the next gap.
    std::vector<Impl::Pending> cut;
    cut.swap(state.pending);
    state.enqueue({Command::Kind::Speak, text, true, 0.0f, {}, now}, true);
    const auto base = now + duration;
    for (auto& line : cut) {
        if (line.until <= now || line.requeues >= requeue_max || line.text == text) continue;
        state.enqueue({Command::Kind::Speak, line.text, false, 0.0f, {}, now}, false);
        ++line.requeues;
        line.until = base + Impl::estimate(line.text);
        state.pending.push_back(std::move(line));
    }
}

void Speech::say_protected(std::string text)
{
    auto& state = *impl_;
    if (!state.accepting()) return;
    text = sanitize_utf8(std::move(text));
    if (text.empty()) return;
    const auto window = Impl::estimate(text);
    say(text, true);
    state.protect_until.store((Impl::Clock::now() + window).time_since_epoch().count(),
                              std::memory_order_release);
}

bool Speech::protected_now() const
{
    return Impl::Clock::now().time_since_epoch().count() <
           impl_->protect_until.load(std::memory_order_acquire);
}

void Speech::release_protection()
{
    impl_->protect_until.store(0, std::memory_order_release);
}

void Speech::drop_requeues()
{
    std::lock_guard lock(impl_->policy_mutex);
    impl_->pending.clear();
}

void Speech::flush_pending()
{
    // A world transition: a line queued a breath before the load described a
    // world that no longer exists, and so did its protection window. The
    // reader itself is left alone; the next interrupt clears it.
    drop_requeues();
    release_protection();
}

void Speech::stop()
{
    if (!impl_->accepting()) return;
    impl_->enqueue({Command::Kind::Stop, {}, false, 0.0f, {}, Impl::Clock::now()}, true);
}

void Speech::set_rate(int percent)
{
    if (!impl_->accepting()) return;
    impl_->enqueue({Command::Kind::Rate, {}, false, normalized(percent), {}, Impl::Clock::now()}, false);
}

void Speech::set_volume(int percent)
{
    if (!impl_->accepting()) return;
    impl_->enqueue({Command::Kind::Volume, {}, false, normalized(percent), {}, Impl::Clock::now()}, false);
}

void Speech::set_pitch(int percent)
{
    if (!impl_->accepting()) return;
    impl_->enqueue({Command::Kind::Pitch, {}, false, normalized(percent), {}, Impl::Clock::now()}, false);
}

void Speech::set_braille(std::string_view mode)
{
    if (!impl_->accepting()) return;
    auto value = BrailleMode::Auto;
    if (mode == "on") value = BrailleMode::On;
    else if (mode == "off") value = BrailleMode::Off;
    impl_->enqueue({Command::Kind::Braille, {}, false, 0.0f, value, Impl::Clock::now()}, false);
}

std::vector<std::string> Speech::recent(std::size_t count) const
{
    const auto& state = *impl_;
    std::lock_guard lock(state.policy_mutex);
    count = std::min({count, recent_max, state.recent_count});
    std::vector<std::string> lines;
    lines.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        lines.push_back(state.recent_lines[(state.recent_count - 1 - i) % recent_max]);
    return lines;
}

std::uint64_t Speech::calls() const
{
    return impl_->calls.load(std::memory_order_relaxed);
}

void Speech::shutdown()
{
    impl_->shutdown();
}

double Speech::speak_seconds(std::string_view text)
{
    double units = 0;
    bool malformed = false;
    for (std::size_t i = 0; i < text.size();) {
        char32_t code_point = 0;
        const auto length = utf8_sequence(text, i, code_point);
        if (!length) {
            malformed = true;
            break;
        }
        int weight = 1;
        if (code_point >= ideograph_ranges.front().first) {
            for (const auto& [low, high] : ideograph_ranges) {
                if (code_point >= low && code_point <= high) {
                    weight = ideograph_weight;
                    break;
                }
            }
        }
        units += weight;
        i += length;
    }
    // Counted in characters, not bytes: bytes over-charged Cyrillic, Thai and
    // Arabic two to three times. Malformed input falls back to the byte count
    // rather than taking the utterance down.
    if (malformed) units = static_cast<double>(text.size());
    return std::min(speech_cap_seconds, speech_tail_seconds + units / chars_per_second);
}

std::string Speech::sanitize_utf8(std::string text)
{
    if (const auto nul = text.find('\0'); nul != std::string::npos) text.resize(nul);
    if (text.size() <= max_text_bytes && well_formed(text)) return text;
    std::string clean;
    clean.reserve(std::min(text.size(), max_text_bytes));
    for (std::size_t i = 0; i < text.size();) {
        char32_t code_point = 0;
        const auto length = utf8_sequence(text, i, code_point);
        if (!length) {
            ++i;  // drop the malformed byte, keep the line
            continue;
        }
        if (clean.size() + length > max_text_bytes) break;  // cap on a character boundary
        clean.append(text, i, length);
        i += length;
    }
    return clean;
}

}
