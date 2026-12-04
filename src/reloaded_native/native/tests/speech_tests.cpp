// Offline tests for the native speech service. A fake provider stands in for
// prism.dll so the worker, the mailbox and the speech.lua policies are
// exercised deterministically: requests are queued while the fake holds the
// worker in open(), then released and drained in order.
//
// Delivery rule the expectations rely on: an interrupt purges every utterance
// still waiting in the mailbox (the reader would cut them within the same
// instant anyway) and then re-appends the queued lines that are eligible for
// a requeue. Queued lines (interrupt=false) purge nothing.
//
// Set KAKAROT_SPEECH_TEST_PRISM_DLL to an absolute prism.dll path to also run
// the real-library smoke test (load, fingerprint, init, select, shutdown;
// nothing is spoken).

#include "speech.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace kakarot::native;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

void require(bool condition, const std::string& message)
{
    if (condition) return;
    std::cerr << "FAIL - " << message << '\n';
    std::exit(1);
}

bool near(double a, double b)
{
    return std::abs(a - b) < 1e-9;
}

std::string repeat(std::string_view unit, std::size_t count)
{
    std::string text;
    for (std::size_t i = 0; i < count; ++i) text += unit;
    return text;
}

template<class Predicate>
bool wait_until(Predicate predicate, std::chrono::milliseconds timeout = 5000ms)
{
    const auto deadline = Clock::now() + timeout;
    while (!predicate()) {
        if (Clock::now() >= deadline) return false;
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

// ---- fake screen reader --------------------------------------------------

struct Event {
    std::string backend;
    std::string kind;
    std::string text;
    bool interrupt;
    float value;
};

Event event(std::string backend, std::string kind, std::string text = {}, bool interrupt = false,
            float value = 0.0f)
{
    return {std::move(backend), std::move(kind), std::move(text), interrupt, value};
}

class Recorder {
public:
    void add(Event entry)
    {
        {
            std::lock_guard lock(mutex_);
            events_.push_back(std::move(entry));
        }
        changed_.notify_all();
    }

    bool wait_calls(std::size_t count, std::chrono::milliseconds timeout = 5000ms)
    {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return call_count() >= count; });
    }

    std::vector<Event> events() const
    {
        std::lock_guard lock(mutex_);
        return events_;
    }

    // Everything except destructor notices, which depend on timing.
    std::vector<Event> calls() const
    {
        std::vector<Event> result;
        for (auto& entry : events())
            if (entry.kind != "destroyed") result.push_back(entry);
        return result;
    }

private:
    std::size_t call_count() const
    {
        std::size_t count = 0;
        for (const auto& entry : events_)
            if (entry.kind != "destroyed") ++count;
        return count;
    }

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<Event> events_;
};

struct Behaviour {
    std::optional<std::uint64_t> features = speech_feature_braille;
    bool braille_available = true;
    // Error for one speak() of this text; 0 means success.
    std::string failing_text{};
    int failure_code = 9;  // PRISM_ERROR_INTERNAL
};

Behaviour plain(std::optional<std::uint64_t> features = std::uint64_t{0})
{
    Behaviour behaviour;
    behaviour.features = features;
    return behaviour;
}

Behaviour failing_on(std::string text)
{
    Behaviour behaviour = plain();
    behaviour.failing_text = std::move(text);
    return behaviour;
}

Behaviour without_braille_entry()
{
    Behaviour behaviour = plain(std::nullopt);
    behaviour.braille_available = false;
    return behaviour;
}

struct Plan {
    std::string name;  // empty: no backend available
    Behaviour behaviour;
};

// Shared between the test and the provider the worker owns and destroys.
struct FakeControl {
    std::mutex mutex;
    std::condition_variable changed;
    bool released{};
    bool refuse_open{};
    std::deque<Plan> plans;
    std::atomic<int> creates{0};
    std::atomic<bool> availability{false};
    std::function<void()> wake;

    void release()
    {
        {
            std::lock_guard lock(mutex);
            released = true;
        }
        changed.notify_all();
    }

    // From now on `next` is the best backend every probe finds.
    void plan(Plan next)
    {
        std::lock_guard lock(mutex);
        plans.clear();
        plans.push_back(std::move(next));
    }

    void signal_availability()
    {
        availability.store(true);
        std::function<void()> wake_copy;
        {
            std::lock_guard lock(mutex);
            wake_copy = wake;
        }
        if (wake_copy) wake_copy();
    }
};

class FakeBackend final : public SpeechBackend {
public:
    FakeBackend(std::string name, std::shared_ptr<Recorder> recorder, Behaviour behaviour)
        : name_(std::move(name)), recorder_(std::move(recorder)), behaviour_(std::move(behaviour)) {}
    ~FakeBackend() override { recorder_->add(event(name_, "destroyed")); }

    std::string name() const override { return name_; }
    std::optional<std::uint64_t> features() const override { return behaviour_.features; }
    bool braille_available() const override { return behaviour_.braille_available; }
    int speak(const std::string& text, bool interrupt) override
    {
        recorder_->add(event(name_, "speak", text, interrupt));
        if (!behaviour_.failing_text.empty() && text == behaviour_.failing_text) {
            behaviour_.failing_text.clear();
            return behaviour_.failure_code;
        }
        return 0;
    }
    int braille(const std::string& text) override
    {
        recorder_->add(event(name_, "braille", text));
        return 0;
    }
    int stop() override
    {
        recorder_->add(event(name_, "stop"));
        return 0;
    }
    int set_rate(float value) override
    {
        recorder_->add(event(name_, "rate", {}, false, value));
        return 0;
    }
    int set_volume(float value) override
    {
        recorder_->add(event(name_, "volume", {}, false, value));
        return 0;
    }
    int set_pitch(float value) override
    {
        recorder_->add(event(name_, "pitch", {}, false, value));
        return 3;  // PRISM_ERROR_NOT_IMPLEMENTED, as a screen reader answers
    }

private:
    std::string name_;
    std::shared_ptr<Recorder> recorder_;
    Behaviour behaviour_;
};

class FakeProvider final : public SpeechProvider {
public:
    FakeProvider(std::shared_ptr<Recorder> recorder, std::shared_ptr<FakeControl> control)
        : recorder_(std::move(recorder)), control_(std::move(control)) {}

    bool open(std::function<void()> wake, std::string& error) override
    {
        std::unique_lock lock(control_->mutex);
        control_->wake = std::move(wake);
        control_->changed.wait(lock, [&] { return control_->released; });
        if (control_->refuse_open) {
            error = "fake library refused";
            return false;
        }
        return true;
    }

    std::unique_ptr<SpeechBackend> create_best() override
    {
        control_->creates.fetch_add(1);
        Plan plan;
        {
            std::lock_guard lock(control_->mutex);
            if (control_->plans.empty()) return nullptr;
            plan = control_->plans.front();
            if (control_->plans.size() > 1) control_->plans.pop_front();  // the last plan repeats
        }
        if (plan.name.empty()) return nullptr;
        return std::make_unique<FakeBackend>(plan.name, recorder_, plan.behaviour);
    }

    bool take_availability_change() override { return control_->availability.exchange(false); }
    std::string describe() const override { return "fake screen reader library"; }
    std::string error_text(int code) const override { return "fake error " + std::to_string(code); }

private:
    std::shared_ptr<Recorder> recorder_;
    std::shared_ptr<FakeControl> control_;
};

std::filesystem::path log_file;

struct Harness {
    std::shared_ptr<Recorder> recorder = std::make_shared<Recorder>();
    std::shared_ptr<FakeControl> control = std::make_shared<FakeControl>();
    Speech speech;

    explicit Harness(std::vector<Plan> plans, Speech::Tuning tuning = {}) : speech(tuning)
    {
        for (auto& plan : plans) control->plans.push_back(std::move(plan));
        require(speech.start(std::make_unique<FakeProvider>(recorder, control), log_file),
                "fake provider did not start");
        require(speech.status() == Speech::Status::Starting, "status is not Starting after start");
    }

    void release_and_wait_ready()
    {
        control->release();
        require(wait_until([&] { return speech.ready(); }), "worker never became ready");
    }

    std::vector<Event> drain(std::size_t expected)
    {
        require(recorder->wait_calls(expected), "expected " + std::to_string(expected) +
                                                    " backend calls, saw " +
                                                    std::to_string(recorder->calls().size()));
        // Give a wrongly extra call a chance to show up before comparing.
        std::this_thread::sleep_for(30ms);
        return recorder->calls();
    }
};

bool is(const Event& entry, std::string_view kind, std::string_view text, bool interrupt = false)
{
    return entry.kind == kind && entry.text == text && entry.interrupt == interrupt;
}

std::string describe(const std::vector<Event>& events)
{
    std::string text;
    for (const auto& entry : events) {
        text += " [" + entry.backend + " " + entry.kind;
        if (!entry.text.empty()) text += " '" + entry.text + "'";
        if (entry.kind == "speak") text += entry.interrupt ? " !" : " +";
        if (entry.kind == "rate" || entry.kind == "volume" || entry.kind == "pitch")
            text += " " + std::to_string(entry.value);
        text += "]";
    }
    return text;
}

// Queues `requests` against a gated fake backend, releases, and returns the
// backend calls once `expected` of them arrived.
std::vector<Event> run_batch(const std::function<void(Speech&)>& requests, std::size_t expected,
                             Behaviour behaviour = plain())
{
    Harness h({{"FakeNVDA", behaviour}});
    requests(h.speech);
    h.release_and_wait_ready();
    return h.drain(expected);
}

// ---- tests -------------------------------------------------------------------

void test_speak_seconds()
{
    const auto old_byte_model = [](const std::string& s) {
        return std::min(6.0, 0.5 + static_cast<double>(s.size()) / 14.0);
    };
    const std::string han = "\xE4\xB8\x80";      // U+4E00
    const std::string kana = "\xE3\x81\x82";     // U+3042
    const std::string hangul = "\xEA\xB0\x80";   // U+AC00
    const std::string cyrillic = "\xD0\x92";     // U+0412
    const std::string thai = "\xE0\xB8\x81";     // U+0E01
    const std::string arabic = "\xD9\x85";       // U+0645
    for (const auto& ideograph : {han, kana, hangul}) {
        const auto text = repeat(ideograph, 8);
        require(near(Speech::speak_seconds(text), old_byte_model(text)),
                "ideographic script changed its estimate");
    }
    const auto latin = repeat("a", 8);
    for (const auto& letter : {cyrillic, thai, arabic}) {
        const auto text = repeat(letter, 8);
        require(near(Speech::speak_seconds(text), Speech::speak_seconds(latin)),
                "alphabetic multi-byte script does not cost the same as Latin letters");
        require(Speech::speak_seconds(text) < old_byte_model(text),
                "alphabetic multi-byte script is not shorter than the byte model");
    }
    require(near(Speech::speak_seconds("Bulma esta aqui"), old_byte_model("Bulma esta aqui")),
            "ascii estimate changed");
    require(near(Speech::speak_seconds(""), 0.5), "empty text is not just the tail");
    require(near(Speech::speak_seconds(repeat("a", 5000)), 6.0), "long line is not capped");
    require(near(Speech::speak_seconds(repeat(han, 5000)), 6.0), "wall of hanzi is not capped");
    require(near(Speech::speak_seconds("\xE5"), 0.5 + 1.0 / 14.0),
            "malformed utf-8 did not fall back to the byte count");
    require(near(Speech::speak_seconds("ab\xC3("), 0.5 + 4.0 / 14.0),
            "a bad continuation byte did not fall back to the byte count");
    std::cout << "ok   - speak_seconds matches the speech.lua model\n";
}

void test_sanitize()
{
    require(Speech::sanitize_utf8(std::string("abc\0def", 7)) == "abc", "NUL did not end the text");
    require(Speech::sanitize_utf8("caf\xC3\xA9") == "caf\xC3\xA9", "valid utf-8 was altered");
    require(Speech::sanitize_utf8("a\xE5" "b") == "ab", "a lone lead byte was not dropped");
    require(Speech::sanitize_utf8("\xC0\xAF").empty(), "an overlong encoding survived");
    require(Speech::sanitize_utf8("\xED\xA0\x80x") == "x", "a surrogate survived");
    require(Speech::sanitize_utf8("\xF4\x90\x80\x80x") == "x", "a code point above U+10FFFF survived");
    const std::string cjk = "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xED\x95\x9C\xEA\xB8\x80";
    require(Speech::sanitize_utf8(cjk) == cjk, "CJK text was altered");
    const auto capped = Speech::sanitize_utf8(repeat("\xE4\xB8\x80", Speech::max_text_bytes / 3 + 10));
    require(capped.size() <= Speech::max_text_bytes && capped.size() % 3 == 0,
            "cap did not fall on a character boundary");
    std::cout << "ok   - sanitize_utf8 drops only what PRISM would refuse\n";
}

void test_inert_before_start()
{
    Speech speech;
    require(speech.status() == Speech::Status::Idle, "fresh service is not Idle");
    require(!speech.ready(), "fresh service claims ready");
    require(speech.backend_name() == "none", "fresh service names a backend");
    speech.say("nothing");
    speech.say_protected("nothing");
    speech.stop();
    speech.set_rate(50);
    speech.set_braille("on");
    speech.set_foreground(false);
    speech.flush_pending();
    require(!speech.protected_now(), "protection without a start");
    require(speech.recent().empty(), "recent lines without a start");
    speech.shutdown();
    require(speech.status() == Speech::Status::Idle, "shutdown of an idle service changed its status");
    std::cout << "ok   - unstarted service is inert\n";
}

void test_start_rejects_bad_paths()
{
    Speech speech;
    require(!speech.start(std::filesystem::path("relative") / "prism.dll", log_file),
            "a relative library path was accepted");
    require(!speech.start(std::filesystem::temp_directory_path() / "kakarot-missing-prism.dll", log_file),
            "a missing library was accepted");
    require(speech.status() == Speech::Status::Idle, "a refused start changed the status");
    std::cout << "ok   - start refuses relative and missing library paths\n";
}

void test_open_failure()
{
    Harness h({{"FakeNVDA", {}}});
    h.control->refuse_open = true;
    h.speech.say("lost");
    h.control->release();
    require(wait_until([&] { return h.speech.status() == Speech::Status::Failed; }),
            "a refused library did not fail the service");
    require(h.speech.backend_name() == "none", "a failed service names a backend");
    h.speech.say("ignored");
    h.speech.shutdown();
    require(h.speech.status() == Speech::Status::Stopped, "shutdown after failure is not Stopped");
    require(h.recorder->calls().empty(), "a failed library received calls");
    std::cout << "ok   - library failure is reported and leaves the service inert\n";
}

void test_ordering_requeue_and_settings()
{
    Harness h({{"FakeNVDA", {}}});
    h.speech.say("toast", false);
    h.speech.say("card", false, true);
    h.speech.say("Menu", true);
    h.speech.set_rate(50);
    h.speech.set_volume(100);
    h.speech.set_pitch(25);
    h.speech.set_braille("on");
    const auto recent = h.speech.recent();
    require(recent.size() == 3 && recent[0] == "Menu" && recent[2] == "toast",
            "recent lines are not newest first");
    h.release_and_wait_ready();
    require(h.speech.backend_name() == "FakeNVDA", "backend name not reported");
    const auto events = h.drain(7);
    // The interrupt purges both waiting lines; "toast" comes back behind it
    // because it was eligible for a requeue, "card" (no_requeue) does not.
    require(events.size() == 7 && is(events[0], "speak", "Menu", true) &&
                is(events[1], "braille", "Menu") && is(events[2], "speak", "toast") &&
                is(events[3], "braille", "toast") && events[4].kind == "rate" &&
                near(events[4].value, 0.5) && events[5].kind == "volume" && near(events[5].value, 1.0) &&
                events[6].kind == "pitch" && near(events[6].value, 0.25),
            "unexpected sequence:" + describe(events));
    require(h.speech.calls() == 2, "speak call count is not 2");
    std::cout << "ok   - interrupt purges, requeues once, settings follow in order\n";
}

void test_requeue_cap_and_same_text()
{
    auto events = run_batch([](Speech& s) {
        s.say("t", false);
        s.say("A", true);
    }, 2);
    require(events.size() == 2 && is(events[0], "speak", "A", true) && is(events[1], "speak", "t"),
            "one interrupt did not requeue the cut line:" + describe(events));

    events = run_batch([](Speech& s) {
        s.say("t", false);
        s.say("A", true);
        s.say("B", true);
    }, 2);
    require(events.size() == 2 && is(events[0], "speak", "B", true) && is(events[1], "speak", "t"),
            "consecutive interrupts did not collapse to the last with the requeue:" + describe(events));

    events = run_batch([](Speech& s) {
        s.say("t", false);
        s.say("A", true);
        s.say("B", true);
        s.say("C", true);
    }, 1);
    require(events.size() == 1 && is(events[0], "speak", "C", true),
            "a line was requeued more than twice:" + describe(events));

    events = run_batch([](Speech& s) {
        s.say("same", false);
        s.say("same", true);
    }, 1);
    require(events.size() == 1 && is(events[0], "speak", "same", true),
            "a line was requeued behind itself:" + describe(events));
    std::cout << "ok   - a line is requeued at most twice and never behind itself\n";
}

void test_drop_flush_and_protection()
{
    auto events = run_batch([](Speech& s) {
        s.say("x", false);
        s.drop_requeues();
        s.say("Y", true);
    }, 1);
    require(events.size() == 1 && is(events[0], "speak", "Y", true),
            "drop_requeues did not forget the queued line:" + describe(events));

    events = run_batch([](Speech& s) {
        s.say("z", false);
        s.flush_pending();
        s.say("Q", true);
    }, 1);
    require(events.size() == 1 && is(events[0], "speak", "Q", true),
            "flush_pending did not forget the queued line:" + describe(events));

    events = run_batch([](Speech& s) {
        s.say("z", false);
        s.say("Q", true);
    }, 2);
    require(events.size() == 2 && is(events[1], "speak", "z"),
            "control batch without a flush lost the requeue:" + describe(events));

    Harness h({{"FakeNVDA", plain()}});
    h.speech.say_protected("Important notice");
    require(h.speech.protected_now(), "say_protected did not protect");
    h.speech.release_protection();
    require(!h.speech.protected_now(), "release_protection did not release");
    h.speech.say_protected("Another notice");
    require(h.speech.protected_now(), "second say_protected did not protect");
    h.speech.flush_pending();
    require(!h.speech.protected_now(), "flush_pending kept the protection window");
    h.release_and_wait_ready();
    events = h.drain(1);
    require(events.size() == 1 && is(events[0], "speak", "Another notice", true),
            "protected lines did not reach the reader as interrupts:" + describe(events));
    std::cout << "ok   - drop_requeues, flush_pending and protection behave\n";
}

void test_foreground()
{
    Harness h({{"FakeNVDA", plain()}});
    h.speech.say("queued before alt-tab", false);
    h.speech.set_foreground(false);
    h.speech.say("hidden", true);
    h.speech.set_foreground(true);
    h.speech.say("shown", true);
    h.release_and_wait_ready();
    const auto events = h.drain(1);
    require(events.size() == 1 && is(events[0], "speak", "shown", true),
            "unexpected sequence:" + describe(events));
    std::cout << "ok   - background speech is dropped, foreground speech resumes\n";
}

void test_braille_modes()
{
    auto events = run_batch([](Speech& s) {
        s.set_braille("auto");
        s.say("a", false, true);
        s.set_braille("on");
        s.say("b", false, true);
        s.set_braille("off");
        s.say("c", false, true);
    }, 4, plain(std::uint64_t{0}));
    require(events.size() == 4 && is(events[0], "speak", "a") && is(events[1], "speak", "b") &&
                is(events[2], "braille", "b") && is(events[3], "speak", "c"),
            "unexpected sequence:" + describe(events));

    events = run_batch([](Speech& s) {
        s.set_braille("auto");
        s.say("d", false, true);
    }, 2, plain(std::nullopt));
    require(events.size() == 2 && is(events[1], "braille", "d"),
            "auto did not fail open on an unknown feature set:" + describe(events));

    events = run_batch([](Speech& s) {
        s.set_braille("on");
        s.say("e", false, true);
    }, 1, without_braille_entry());
    require(events.size() == 1 && events[0].kind == "speak",
            "braille was attempted without an entry point:" + describe(events));
    std::cout << "ok   - braille auto/on/off resolve against backend features\n";
}

void test_error_recreates_backend()
{
    Harness h({{"FakeNVDA#1", failing_on("a")}, {"FakeNVDA#2", plain()}});
    h.speech.set_rate(25);
    h.speech.say("a", false, true);
    h.speech.say("b", false, true);
    h.release_and_wait_ready();
    const auto events = h.drain(5);
    require(events.size() == 5 && events[0].backend == "FakeNVDA#1" && events[0].kind == "rate" &&
                events[1].backend == "FakeNVDA#1" && is(events[1], "speak", "a") &&
                events[2].backend == "FakeNVDA#1" && events[2].kind == "stop" &&
                events[3].backend == "FakeNVDA#2" && events[3].kind == "rate" && near(events[3].value, 0.25) &&
                events[4].backend == "FakeNVDA#2" && is(events[4], "speak", "b"),
            "unexpected sequence:" + describe(events));
    require(h.control->creates.load() == 2, "backend was not re-created exactly once");
    require(h.speech.backend_name() == "FakeNVDA#2", "name did not follow the re-created backend");
    std::cout << "ok   - a fatal speak error re-creates the backend and re-applies settings\n";
}

void test_availability_switch()
{
    Harness h({{"SAPI", plain()}});
    h.release_and_wait_ready();
    require(h.speech.backend_name() == "SAPI", "initial backend is not SAPI");
    // Same winner: the probe instance is discarded and the current one kept.
    h.control->signal_availability();
    require(wait_until([&] { return h.control->creates.load() == 2; }), "availability did not re-probe");
    h.speech.say("still sapi", true);
    auto events = h.drain(1);
    require(events.size() == 1 && events[0].backend == "SAPI", "same-name probe replaced the backend");
    // NVDA started: the next best differs, so the service switches.
    h.control->plan({"NVDA", plain(speech_feature_braille)});
    h.control->signal_availability();
    require(wait_until([&] { return h.speech.backend_name() == "NVDA"; }), "did not switch to NVDA");
    h.speech.say("now nvda", true);
    events = h.drain(4);
    require(events.size() == 4 && events[1].backend == "SAPI" && events[1].kind == "stop" &&
                events[2].backend == "NVDA" && is(events[2], "speak", "now nvda", true) &&
                events[3].backend == "NVDA" && is(events[3], "braille", "now nvda"),
            "unexpected sequence:" + describe(events));
    std::cout << "ok   - availability changes re-select the best backend\n";
}

void test_stale_lines_are_dropped()
{
    Speech::Tuning tuning;
    tuning.stale_after = 100ms;
    Harness h({{"FakeNVDA", plain()}}, tuning);
    h.speech.say("old", false, true);
    std::this_thread::sleep_for(250ms);
    h.release_and_wait_ready();
    h.speech.say("fresh", false, true);
    const auto events = h.drain(1);
    require(events.size() == 1 && is(events[0], "speak", "fresh"),
            "a stale line was spoken:" + describe(events));
    std::cout << "ok   - lines older than the stale window are dropped\n";
}

void test_no_backend_then_retry()
{
    Speech::Tuning tuning;
    tuning.retry_initial = 30ms;
    tuning.retry_max = 60ms;
    Harness h({{"", {}}, {"", {}}, {"SAPI", plain()}}, tuning);
    h.control->release();
    require(wait_until([&] { return h.speech.status() == Speech::Status::NoBackend; }),
            "no-backend state was not reported");
    h.speech.say("hello", true);
    require(wait_until([&] { return h.speech.ready(); }), "retry never found a backend");
    const auto events = h.drain(1);
    require(events.size() == 1 && is(events[0], "speak", "hello", true),
            "a line queued without a backend was lost:" + describe(events));
    require(h.control->creates.load() >= 3, "retry did not probe repeatedly");
    std::cout << "ok   - lines wait for a late backend and retries back off\n";
}

void test_stop_purges()
{
    // The reader is told to stop before "c"; a and b were never delivered but
    // stay eligible for the requeue an interrupt performs, as in speech.lua.
    const auto events = run_batch([](Speech& s) {
        s.say("a", false);
        s.say("b", false);
        s.stop();
        s.say("c", true);
    }, 4);
    require(events.size() == 4 && events[0].kind == "stop" && is(events[1], "speak", "c", true) &&
                is(events[2], "speak", "a") && is(events[3], "speak", "b"),
            "unexpected sequence:" + describe(events));
    std::cout << "ok   - stop purges undelivered lines\n";
}

void test_overflow_keeps_newest()
{
    Speech::Tuning tuning;
    tuning.max_queued = 3;
    Harness h({{"FakeNVDA", plain()}}, tuning);
    for (int i = 1; i <= 5; ++i) h.speech.say("line " + std::to_string(i), false, true);
    h.release_and_wait_ready();
    const auto events = h.drain(3);
    require(events.size() == 3 && is(events[0], "speak", "line 3") && is(events[2], "speak", "line 5"),
            "overflow did not keep the newest lines:" + describe(events));
    std::cout << "ok   - a full mailbox drops the oldest lines\n";
}

void test_shutdown()
{
    Harness h({{"FakeNVDA", plain()}});
    h.release_and_wait_ready();
    h.speech.shutdown();
    require(h.speech.status() == Speech::Status::Stopped, "shutdown did not stop");
    require(h.speech.backend_name() == "none", "backend name survived shutdown");
    h.speech.say("after", true);
    h.speech.shutdown();
    require(!h.speech.start(std::make_unique<FakeProvider>(h.recorder, h.control), log_file),
            "a stopped service restarted");
    const auto events = h.recorder->events();
    require(!events.empty() && events.back().kind == "destroyed", "backend was not destroyed on shutdown");
    for (const auto& entry : events) require(entry.text != "after", "a line was spoken after shutdown");
    std::cout << "ok   - shutdown joins the worker and destroys the backend\n";
}

void test_log_lines()
{
    std::ifstream file(log_file);
    const std::string text{std::istreambuf_iterator<char>(file), {}};
    const auto has = [&](std::string_view needle) { return text.find(needle) != std::string::npos; };
    require(has("speech: loaded fake screen reader library"), "log lacks the library line");
    require(has("speech: backend: FakeNVDA, features 0x10"), "log lacks the backend line");
    require(has("braille output ON (mode=on, backend=FakeNVDA)"), "log lacks the braille resolution");
    require(has("speak failed: fake error 9"), "log lacks the speak error");
    require(has("(re-created after an error)"), "log lacks the re-creation");
    require(has("pitch not applied by FakeNVDA: fake error 3"), "log lacks the unsupported parameter");
    require(has("no usable screen reader yet; retrying"), "log lacks the no-backend line");
    require(has("dropped a stale line after"), "log lacks the stale drop");
    require(has("queued line(s) dropped: mailbox full"), "log lacks the overflow line");
    require(has("unavailable: fake library refused"), "log lacks the open failure");
    std::cout << "ok   - the log names every state change\n";
}

void test_real_library()
{
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)  // getenv: one read of one variable at startup
#endif
    const char* path = std::getenv("KAKAROT_SPEECH_TEST_PRISM_DLL");
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    if (!path || !*path) {
        std::cout << "skip - real prism.dll smoke (set KAKAROT_SPEECH_TEST_PRISM_DLL)\n";
        return;
    }
    Speech speech;
    require(speech.start(std::filesystem::path(path), log_file), "real library did not start");
    require(wait_until([&] { return speech.status() != Speech::Status::Starting; }, 15000ms),
            "real library never left Starting");
    const auto status = speech.status();
    require(status != Speech::Status::Failed, "real library failed to initialize (see the log)");
    std::cout << "ok   - real prism.dll: status "
              << (status == Speech::Status::Ready ? "Ready" : "NoBackend") << ", backend "
              << speech.backend_name() << '\n';
    // Nothing is spoken or stopped: a developer's own screen reader may be in use.
    speech.shutdown();
    require(speech.status() == Speech::Status::Stopped, "real library did not shut down");
}

}

int main(int argc, char** argv)
{
    log_file = argc > 1 ? std::filesystem::path(argv[1])
                        : std::filesystem::temp_directory_path() / "kakarot-speech-tests.log";
    {
        std::ofstream clear(log_file, std::ios::trunc);
    }
    test_speak_seconds();
    test_sanitize();
    test_inert_before_start();
    test_start_rejects_bad_paths();
    test_open_failure();
    test_ordering_requeue_and_settings();
    test_requeue_cap_and_same_text();
    test_drop_flush_and_protection();
    test_foreground();
    test_braille_modes();
    test_error_recreates_backend();
    test_availability_switch();
    test_stale_lines_are_dropped();
    test_no_backend_then_retry();
    test_stop_purges();
    test_overflow_keeps_newest();
    test_shutdown();
    test_log_lines();
    test_real_library();
    std::cout << "all speech checks passed\n";
}
