#pragma once

#include "reader.h"

#include <cstdint>
#include <memory>
#include <span>

namespace kakarot::native {

// Engine evidence that the shared Ui does not expose. Every answer may be
// unknown (nullopt, an empty ref or false), and every caller fails open on an
// unknown answer: an unreadable signal never silences a line. Every engine
// call made through this interface is a read-only reflected getter.
class DialogueEngine {
public:
    virtual ~DialogueEngine() = default;
    // A float member of a reflected struct property, e.g. UImage ColorAndOpacity.A.
    virtual std::optional<float> struct_float(const ObjectRef& owner, std::string_view member,
                                              std::string_view field) = 0;
    // A reflected float property, e.g. UWidget RenderOpacity.
    virtual std::optional<float> float_property(const ObjectRef& owner, std::string_view member) = 0;
    // An integer member of a reflected struct property, e.g. Option.EnableSubtitle.
    virtual std::optional<std::int64_t> struct_integer(const ObjectRef& owner, std::string_view member,
                                                       std::string_view field) = 0;
    // An argument-free reflected bool getter, e.g. IsEnd or IsPlaying.
    virtual std::optional<bool> predicate(const ObjectRef& owner, std::string_view function) = 0;
    // UUserWidget::IsAnimationPlaying(animation).
    virtual std::optional<bool> animation_playing(const ObjectRef& widget, const ObjectRef& animation) = 0;
    // An argument-free reflected UObject getter, e.g. GetDemoManageComponent.
    virtual ObjectRef object_getter(const ObjectRef& owner, std::string_view function) = 0;
    // UEventBlueprintFunctionLibrary::GetMessageFromID in the game's current language.
    virtual std::optional<std::string> message(std::string_view id) = 0;
    // Base of the main executable image, or 0 when unknown.
    virtual std::uintptr_t image_base() const = 0;
    // Guarded absolute read for opaque native records. False on any fault.
    virtual bool copy(std::uintptr_t address, std::span<std::byte> output) = 0;
};

// The engine-backed evidence used in game. Calls run on the viewport thread.
std::shared_ptr<DialogueEngine> make_dialogue_engine(Unreal421& engine);

enum class DialogueSurface { None, Subtitles, TalkWindow, NaviWindow, Bubble };

// Verified voice-cue association: the game's message ID for the sentence and
// the message ID of the speaker's name. IDs only, never dialogue text.
struct VoiceCue {
    std::int32_t cue{};
    const char* message{};
    const char* speaker{};
};

struct VoiceBank {
    const char* asset{};
    const char* name{};
    std::span<const VoiceCue> cues;
};

std::span<const VoiceBank> voice_catalog() noexcept;
const VoiceCue* find_voice_cue(std::string_view asset, std::string_view bank, std::int32_t cue) noexcept;

// Code bytes the voice and scene probes require at fixed RVAs of the original
// Steam executable. Any mismatch disables that probe for the image, which
// leaves every line readable. HD never runs either probe.
struct CodeSignature {
    std::uintptr_t rva{};
    std::string_view bytes;
};

std::span<const CodeSignature> voice_code_signatures() noexcept;
std::span<const CodeSignature> scene_code_signatures() noexcept;

// Cue-mute hold for story scenes. A scene surface (cutscene subtitles or the
// navi call) arms it only while the minimap is down. It is held across the
// gaps between lines, and released once free roam has held continuously for
// the same 500 ms, so ambient party chatter while walking does not mute cues.
class SceneHold {
public:
    static constexpr std::chrono::milliseconds hold{500};

    void observe(DialogueSurface surface, bool free_roam, Clock::time_point now);
    bool muted(Clock::time_point now) const { return now < until_; }
    void clear();

private:
    Clock::time_point until_{};
    std::optional<Clock::time_point> roaming_since_;
};

// Response choices and story dialogue, ported from screen_choice.lua and
// screen_dialogue.lua. Text is returned with its markup intact so the
// dispatcher's formatter can resolve input icons.
class Dialogue {
public:
    // A null engine reads text and visibility through the Ui only. Choice
    // highlights then fall back to visibility, the subtitle option and every
    // voice check fail open, and every line is read.
    explicit Dialogue(Unreal421* engine = nullptr);
    explicit Dialogue(std::nullptr_t) : Dialogue(static_cast<Unreal421*>(nullptr)) {}
    explicit Dialogue(std::shared_ptr<DialogueEngine> engine);

    // Yes/No windows and multi-option talk choices: the prompt as the screen
    // and the highlighted option as the item.
    Focus choice(const ReadContext& context);
    // Story lines: subtitles, the NPC talk window, the navi call, speech bubbles.
    Focus read(const ReadContext& context);
    // Clears every per-line latch. The scene cue hold decays on its own clock.
    void reset();

    // Outcomes of the latest read().
    // True while the game's own voice clip is speaking exactly the returned
    // line, proven by the cue's message ID, its sentence and its speaker. The
    // root must drop automatic speech for it and still honor ReadRequest::Repeat.
    bool voiced() const { return voiced_; }
    // True while a story scene owns the screen. The root pauses audio cues.
    bool cue_mute(Clock::time_point now) const { return hold_.muted(now); }
    DialogueSurface surface() const { return line_surface_; }
    // Why the latest line was read or left to the game's voice, for the log.
    const std::string& voice_reason() const { return reason_; }

    // A cached result of comparing code bytes at fixed RVAs of one image base.
    struct BuildCheck {
        std::uintptr_t base{};
        bool supported{};
    };

private:
    struct Line {
        ObjectRef owner;
        DialogueSurface surface{};
        std::string body;
        std::string speaker;
        std::string text;
    };
    struct Decision {
        bool suppress{};
        std::string scene;
        std::string reason;
    };

    Line read_surface(const ReadContext& context);
    Line first_line(const ReadContext& context, std::span<const ObjectRef> hosts,
                    DialogueSurface surface);
    Line bubble_line(const ReadContext& context);
    bool subtitles_enabled(const ReadContext& context);
    Decision decide(const ReadContext& context, const Line& line);
    void clear_line();
    void clear_choice();

    std::shared_ptr<DialogueEngine> engine_;
    SceneHold hold_;

    ObjectRef line_owner_;
    DialogueSurface line_surface_{};
    std::string line_text_;
    // A window over the dialogue (the skip-cinematic question, a pause) stops this reader being
    // polled; when it is polled again the line on screen was already heard, or is the one a skip
    // jumped to. resumed_text_ is held silent until the text changes.
    Clock::time_point last_read_{};
    std::optional<Clock::time_point> resumed_at_;
    std::string resumed_text_;
    std::optional<Decision> decision_;
    std::uint64_t occurrence_{};
    // A voiced line consumed the automatic read. The next line read aloud must
    // speak even if its words equal the one the dispatcher last saw.
    bool invalidated_{};
    bool voiced_{};
    std::string reason_;
    std::optional<BuildCheck> voice_build_;
    std::optional<BuildCheck> scene_build_;

    ObjectRef choice_owner_;
    std::string choice_options_;
    std::string choice_prompt_;
    Clock::time_point choice_since_{};
    // The last resolved highlight. A transient unresolved poll keeps it.
    std::optional<std::size_t> choice_index_;
};

}
