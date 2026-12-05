#include "../dialogue.h"
#include "../dispatcher.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>

using namespace kakarot;
using namespace kakarot::native;
using namespace std::chrono_literals;

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(1);
    }
}

// A widget tree with Unreal's visibility semantics: a node is on screen when it
// and every ancestor are Visible, HitTestInvisible or SelfHitTestInvisible.
class FixtureUi final : public Ui {
public:
    struct Node {
        ObjectRef ref;
        std::vector<std::string> kinds;
        std::string object_path;
        std::string label;
        std::string active_label;
        bool exists{true};
        bool painted{true};
        std::optional<std::uint8_t> slate{std::uint8_t{0}};
        ObjectRef parent;
        std::map<std::string, ObjectRef, std::less<>> members;
        std::map<std::string, std::vector<ObjectRef>, std::less<>> arrays;
        std::vector<std::byte> memory;
    };

    explicit FixtureUi(bool hd_edition = false) : hd_edition_(hd_edition) {}

    ObjectRef add(std::vector<std::string> kinds, std::string path = {}, std::string label = {})
    {
        const auto id = static_cast<std::uint32_t>(nodes_.size() + 1);
        ObjectRef ref{id, 0x1000u + id * 0x10000u, 1, 1, id};
        Node value;
        value.ref = ref;
        value.kinds = std::move(kinds);
        value.object_path = std::move(path);
        value.label = std::move(label);
        nodes_.emplace(id, std::move(value));
        return ref;
    }

    ObjectRef attach(const ObjectRef& owner, std::string_view member, std::string label = {},
                     std::vector<std::string> kinds = {"Widget"})
    {
        auto ref = add(std::move(kinds), {}, std::move(label));
        node(ref).parent = owner;
        node(owner).members.emplace(member, ref);
        return ref;
    }

    template<class T>
    void put(const ObjectRef& ref, std::uint32_t offset, const T& value)
    {
        auto& memory = node(ref).memory;
        if (memory.size() < offset + sizeof value) memory.resize(offset + sizeof value);
        std::memcpy(memory.data() + offset, &value, sizeof value);
    }

    void set_root(UiRoot id, const ObjectRef& ref) { roots_[id] = ref; }
    Node& node(const ObjectRef& ref) { return nodes_.at(ref.index); }
    const Node& node(const ObjectRef& ref) const { return nodes_.at(ref.index); }

    bool hd() const override { return hd_edition_; }
    bool live(const ObjectRef& ref) const override
    {
        const auto found = nodes_.find(ref.index);
        return ref && found != nodes_.end() && found->second.exists && found->second.ref == ref;
    }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view path) override
    {
        for (const auto& [id, n] : nodes_)
            if (n.object_path == path && live(n.ref)) return n.ref;
        return {};
    }
    ObjectRef root(UiRoot id) override
    {
        const auto found = roots_.find(id);
        return found != roots_.end() && live(found->second) ? found->second : ObjectRef{};
    }
    std::vector<ObjectRef> instances(std::string_view kind) override
    {
        std::vector<ObjectRef> matching;
        for (const auto& [id, n] : nodes_) {
            if (!live(n.ref)) continue;
            for (const auto& candidate : n.kinds)
                if (candidate == kind) {
                    matching.push_back(n.ref);
                    break;
                }
        }
        ++instance_queries;
        return matching;
    }
    ObjectRef child(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto& members = node(owner).members;
        const auto found = members.find(member);
        return found != members.end() && live(found->second) ? found->second : ObjectRef{};
    }
    std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto& arrays = node(owner).arrays;
        const auto found = arrays.find(member);
        return found != arrays.end() ? found->second : std::vector<ObjectRef>{};
    }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::string property_text(const ObjectRef&, std::string_view) override { return {}; }
    std::string name(const ObjectRef& ref) override { return path(ref); }
    std::string kind(const ObjectRef& ref) override
    {
        return live(ref) && !node(ref).kinds.empty() ? node(ref).kinds.front() : std::string{};
    }
    std::string path(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).object_path : std::string{};
    }
    std::string text(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).label : std::string{};
    }
    // Same contract as UnrealUi: the active renderer answers only while rendered.
    std::string active_text(const ObjectRef& ref) override
    {
        if (!rendered(ref)) return {};
        return node(ref).active_label.empty() ? node(ref).label : node(ref).active_label;
    }
    std::optional<std::uint8_t> visibility(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).slate : std::nullopt;
    }
    bool on_screen(const ObjectRef& ref) override
    {
        if (!live(ref)) return false;
        const auto flag = node(ref).slate;
        if (!flag || (*flag != 0 && *flag != 3 && *flag != 4)) return false;
        const auto& parent = node(ref).parent;
        return !parent || on_screen(parent);
    }
    bool rendered(const ObjectRef& ref) override
    {
        return on_screen(ref) && node(ref).painted;
    }
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset, std::span<std::byte> output) const override
    {
        if (!live(owner)) return false;
        const auto& memory = node(owner).memory;
        if (offset > memory.size() || output.size() > memory.size() - offset) return false;
        std::memcpy(output.data(), memory.data() + offset, output.size());
        return true;
    }

    unsigned instance_queries{};

private:
    const bool hd_edition_;
    std::map<std::uint32_t, Node> nodes_;
    std::map<UiRoot, ObjectRef> roots_;
};

using Key = std::pair<std::uint32_t, std::string>;

class FakeEngine final : public DialogueEngine {
public:
    std::map<Key, float> floats;
    std::map<Key, std::int64_t> integers;
    std::map<Key, bool> predicates;
    std::map<std::pair<std::uint32_t, std::uint32_t>, bool> animations;
    std::map<Key, ObjectRef> getters;
    std::map<std::string, std::string, std::less<>> messages;
    std::map<std::uintptr_t, std::vector<std::byte>> regions;
    std::uintptr_t base{};
    unsigned copies{};
    unsigned message_calls{};

    std::optional<float> struct_float(const ObjectRef& owner, std::string_view member,
                                      std::string_view field) override
    {
        return lookup(floats, owner, std::string(member) + "." + std::string(field));
    }
    std::optional<float> float_property(const ObjectRef& owner, std::string_view member) override
    {
        return lookup(floats, owner, std::string(member));
    }
    std::optional<std::int64_t> struct_integer(const ObjectRef& owner, std::string_view member,
                                               std::string_view field) override
    {
        return lookup(integers, owner, std::string(member) + "." + std::string(field));
    }
    std::optional<bool> predicate(const ObjectRef& owner, std::string_view function) override
    {
        return lookup(predicates, owner, std::string(function));
    }
    std::optional<bool> animation_playing(const ObjectRef& widget, const ObjectRef& animation) override
    {
        const auto found = animations.find({widget.index, animation.index});
        return found == animations.end() ? std::nullopt : std::optional{found->second};
    }
    ObjectRef object_getter(const ObjectRef& owner, std::string_view function) override
    {
        const auto found = getters.find({owner.index, std::string(function)});
        return found == getters.end() ? ObjectRef{} : found->second;
    }
    std::optional<std::string> message(std::string_view id) override
    {
        ++message_calls;
        const auto found = messages.find(id);
        return found == messages.end() ? std::nullopt : std::optional{found->second};
    }
    std::uintptr_t image_base() const override { return base; }
    bool copy(std::uintptr_t address, std::span<std::byte> output) override
    {
        ++copies;
        for (const auto& [start, bytes] : regions) {
            if (address < start || address - start > bytes.size() ||
                output.size() > bytes.size() - (address - start)) continue;
            std::memcpy(output.data(), bytes.data() + (address - start), output.size());
            return true;
        }
        return false;
    }

    void region(std::uintptr_t start, std::size_t size) { regions[start].resize(size); }
    void bytes(std::uintptr_t start, std::string_view data)
    {
        auto& target = regions[start];
        target.resize(data.size());
        std::memcpy(target.data(), data.data(), data.size());
    }
    template<class T>
    void put(std::uintptr_t address, const T& value)
    {
        for (auto& [start, bytes] : regions) {
            if (address >= start && address + sizeof value <= start + bytes.size()) {
                std::memcpy(bytes.data() + (address - start), &value, sizeof value);
                return;
            }
        }
        require(false, "fixture write outside every region");
    }

private:
    template<class T>
    static std::optional<T> lookup(const std::map<Key, T>& values, const ObjectRef& owner, const std::string& key)
    {
        const auto found = values.find({owner.index, key});
        return found == values.end() ? std::nullopt : std::optional<T>{found->second};
    }
};

const Language& language()
{
    static const Language value;
    return value;
}

ReadContext context_at(Ui& ui, Clock::duration elapsed, bool free_roam = false, bool transition = false)
{
    return ReadContext{ui, language(), Clock::time_point{} + elapsed, free_roam, transition};
}

// The root's contract: the dialogue lane's automatic speech is dropped while the
// game voices the line, and an explicit repeat still speaks it.
struct Root {
    Dispatcher dispatcher;
    Dialogue& dialogue;

    explicit Root(Dialogue& reader) : dialogue(reader)
    {
        dispatcher.add("choice", [this](const ReadContext& c) { return dialogue.choice(c); });
        dispatcher.add("dialogue", [this](const ReadContext& c) { return dialogue.read(c); });
    }

    std::vector<std::string> poll(const ReadContext& context, ReadRequest request = ReadRequest::Automatic)
    {
        auto lines = dispatcher.poll(context, request, false);
        if (request == ReadRequest::Automatic && dispatcher.active() == "dialogue" && dialogue.voiced())
            lines.clear();
        std::vector<std::string> spoken;
        for (auto& line : lines) spoken.push_back(std::move(line.text));
        return spoken;
    }
};

bool says(const std::vector<std::string>& lines, std::string_view text)
{
    return lines.size() == 1 && lines.front() == text;
}

// ---- choices --------------------------------------------------------------------

struct ChoiceScene {
    FixtureUi ui;
    std::shared_ptr<FakeEngine> engine = std::make_shared<FakeEngine>();
    ObjectRef field, quest, window, message, yes, no, yes_hover, no_hover;

    ChoiceScene()
    {
        field = ui.add({"AT_UIFieldManager"});
        ui.set_root(UiRoot::Field, field);
        quest = ui.attach(field, "QuestSub", {}, {"Quest_Sub_C", "AT_UIQuestSub"});
        ui.node(quest).slate = std::uint8_t{1};
        window = ui.attach(quest, "UIChoiceWin", {}, {"Choice_Win_C", "AT_UIChoiceWin"});
        // The choice window renders on its own layer, independent of the quest panel.
        ui.node(window).parent = {};
        message = ui.attach(window, "TextBox_Message", "Go home <span color=\"#ff0\">now</>?");
        yes = ui.attach(window, "UIChoiceCmd_Yes", {}, {"Choice_Cmd_C", "AT_UIChoiceCmd"});
        no = ui.attach(window, "UIChoiceCmd_No", {}, {"Choice_Cmd_C", "AT_UIChoiceCmd"});
        ui.attach(yes, "TextBox_Choice", "Yes");
        ui.attach(no, "TextBox_Choice", "No");
        yes_hover = ui.attach(yes, "HoverImage");
        no_hover = ui.attach(no, "HoverImage");
        alpha(1.0f, 0.0f);
    }

    void alpha(float first, float second)
    {
        engine->floats[{yes_hover.index, "ColorAndOpacity.A"}] = first;
        engine->floats[{no_hover.index, "ColorAndOpacity.A"}] = second;
    }
};

void choice_reads_prompt_and_highlighted_option()
{
    ChoiceScene scene;
    Dialogue reader(scene.engine);
    auto focus = reader.choice(context_at(scene.ui, 0ms));
    require(focus.owner == scene.window && focus.screen == "Go home <span color=\"#ff0\">now</>?" &&
            focus.item == "Yes" && focus.selection_key == "0",
            "a quest Yes/No reads its prompt with markup intact and the highlighted option");

    scene.alpha(0.0f, 1.0f);
    focus = reader.choice(context_at(scene.ui, 100ms));
    require(focus.item == "No" && focus.selection_key == "1", "moving the highlight reads the new option");

    scene.ui.node(scene.message).label = "Something else";
    require(reader.choice(context_at(scene.ui, 200ms)).screen == "Go home <span color=\"#ff0\">now</>?",
            "the prompt is resolved once per choice");

    scene.alpha(0.0f, 0.0f);
    require(reader.choice(context_at(scene.ui, 2s)).item == "No",
            "a transient unlit poll keeps the last resolved option");
    scene.alpha(1.0f, 1.0f);
    require(reader.choice(context_at(scene.ui, 3s)).item == "No",
            "a transient doubly lit poll keeps the last resolved option");

    scene.ui.node(scene.window).slate = std::uint8_t{1};
    require(!reader.choice(context_at(scene.ui, 4s)).owner, "a closed window releases the reader");
    scene.ui.node(scene.window).slate = std::uint8_t{0};
    scene.alpha(1.0f, 0.0f);
    focus = reader.choice(context_at(scene.ui, 5s));
    require(focus.screen == "Something else" && focus.item == "Yes",
            "a reopened choice resolves its new prompt");
    require(!reader.choice(context_at(scene.ui, 6s, false, true)).owner, "a world transition yields");
}

void choice_waits_for_the_highlight_before_the_legacy_fallback()
{
    ChoiceScene scene;
    Dialogue reader(scene.engine);
    scene.alpha(0.0f, 0.0f);
    auto focus = reader.choice(context_at(scene.ui, 0ms));
    require(focus.owner == scene.window && focus.screen.empty() && focus.item.empty(),
            "an unresolved highlight holds the window silent");
    require(reader.choice(context_at(scene.ui, 499ms)).item.empty(), "the hold lasts the settle window");
    focus = reader.choice(context_at(scene.ui, 500ms));
    require(focus.item == "Yes" && focus.screen == "Go home <span color=\"#ff0\">now</>?",
            "after the settle window an unlit choice reads its first option, as screen_choice did");

    ChoiceScene doubled;
    Dialogue second(doubled.engine);
    doubled.alpha(1.0f, 1.0f);
    require(second.choice(context_at(doubled.ui, 0ms)).item.empty(), "two lit rows are not guessed at once");
    require(second.choice(context_at(doubled.ui, 600ms)).item == "No",
            "a persistent double highlight falls back to the last lit row, as screen_choice did");
}

void choice_reads_standalone_rows_and_quest_prompt()
{
    FixtureUi ui;
    auto engine = std::make_shared<FakeEngine>();
    const auto field = ui.add({"AT_UIFieldManager"});
    ui.set_root(UiRoot::Field, field);
    const auto quest = ui.attach(field, "QuestSub", {}, {"Quest_Sub_C", "AT_UIQuestSub"});
    ui.attach(quest, "TextBox_Title", "Bulma's Request");
    ui.attach(quest, "TextBox_Detail", "Find the parts.");
    const auto first = ui.add({"Choice_Cmd_C", "AT_UIChoiceCmd"});
    const auto second = ui.add({"Choice_Cmd_C", "AT_UIChoiceCmd"});
    const auto stale = ui.add({"Choice_Cmd_C", "AT_UIChoiceCmd"});
    ui.attach(first, "Txt_Choice", "Accept");
    ui.attach(second, "Txt_Choice", "Decline");
    ui.attach(stale, "Txt_Choice", "Old option");
    ui.node(stale).slate = std::uint8_t{1};
    const auto first_hover = ui.attach(first, "Dmy_Choice_Hover");
    const auto second_hover = ui.attach(second, "Dmy_Choice_Hover");
    engine->floats[{first_hover.index, "ColorAndOpacity.A"}] = 0.0f;
    engine->floats[{second_hover.index, "ColorAndOpacity.A"}] = 1.0f;

    Dialogue reader(engine);
    const auto focus = reader.choice(context_at(ui, 0ms));
    require(focus.owner == first && focus.screen == "Bulma's Request, Find the parts." &&
            focus.item == "Decline" && focus.selection_key == "1",
            "standalone rows read the sub-story title and description and the lit Blueprint row");
}

void choice_highlight_falls_back_to_visibility_and_animation()
{
    FixtureUi ui;
    auto engine = std::make_shared<FakeEngine>();
    const auto first = ui.add({"AT_UIChoiceCmd"});
    const auto second = ui.add({"AT_UIChoiceCmd"});
    ui.attach(first, "TextBox_Choice", "Fight");
    ui.attach(second, "TextBox_Choice", "Run");
    const auto first_hover = ui.attach(first, "HoverImage");
    const auto second_hover = ui.attach(second, "HoverImage");
    ui.node(first_hover).slate = ui.node(second_hover).slate = std::uint8_t{1};
    const auto first_loop = ui.attach(first, "Anim_Loop", {}, {"WidgetAnimation"});
    const auto second_loop = ui.attach(second, "Anim_Loop", {}, {"WidgetAnimation"});
    engine->animations[{first.index, first_loop.index}] = false;
    engine->animations[{second.index, second_loop.index}] = true;

    Dialogue reader(engine);
    require(reader.choice(context_at(ui, 0ms)).item == "Run",
            "without a readable colour, the playing loop animation marks the row");
    ui.node(first_hover).slate = std::uint8_t{0};
    require(reader.choice(context_at(ui, 100ms)).item == "Run",
            "a doubly lit fallback keeps the resolved row");

    Dialogue engineless;
    ui.node(first_hover).slate = std::uint8_t{3};
    ui.node(second_hover).slate = std::uint8_t{1};
    require(engineless.choice(context_at(ui, 0ms)).item == "Fight",
            "without an engine the visible hover image marks the row");
}

// ---- dialogue lines ----------------------------------------------------------------

struct LineScene {
    FixtureUi ui;
    std::shared_ptr<FakeEngine> engine = std::make_shared<FakeEngine>();
    ObjectRef hud, field, instance, system, subtitles, speaker, body;

    LineScene()
    {
        hud = ui.add({"BP_GameHUD_C", "AT_GameHUD"});
        field = ui.add({"AT_UIFieldManager"});
        instance = ui.add({"BP_ATGameInstance_C"});
        ui.set_root(UiRoot::Hud, hud);
        ui.set_root(UiRoot::Field, field);
        ui.set_root(UiRoot::GameInstance, instance);
        const auto save = ui.attach(instance, "SaveManager", {}, {"ATSaveManager"});
        system = ui.attach(save, "SaveSystem", {}, {"ATSaveSystem"});
        subtitles = ui.attach(hud, "Subtitles", {}, {"Xcmn_Subtitles_C", "ATUISubtitles"});
        ui.node(subtitles).parent = {};
        ui.node(subtitles).slate = std::uint8_t{3};
        speaker = ui.attach(subtitles, "Txt_Name", "Goku");
        body = ui.attach(subtitles, "Txt_Selif", "Hello there.");
    }

    void subtitle_option(std::int64_t value)
    {
        engine->integers[{system.index, "Option.EnableSubtitle"}] = value;
    }
};

void subtitles_read_speaker_and_line()
{
    LineScene scene;
    Dialogue reader(scene.engine);
    auto focus = reader.read(context_at(scene.ui, 0ms));
    require(focus.owner == scene.subtitles && focus.item == "Goku: Hello there." && focus.screen.empty(),
            "a HitTestInvisible subtitle reads Speaker: line");
    require(reader.surface() == DialogueSurface::Subtitles, "the subtitle surface is reported");
    require(!reader.voiced() && reader.voice_reason() == "voice_unknown",
            "an unproven voice leaves the line to the reader");

    scene.ui.node(scene.speaker).slate = std::uint8_t{1};
    require(reader.read(context_at(scene.ui, 100ms)).item == "Hello there.",
            "a collapsed speaker node keeps stale text and is not read");
    scene.ui.node(scene.speaker).slate = std::uint8_t{0};
    scene.ui.node(scene.body).painted = false;
    require(!reader.read(context_at(scene.ui, 200ms)).owner, "a faded line is not read");
    scene.ui.node(scene.body).painted = true;
    scene.ui.node(scene.subtitles).slate = std::uint8_t{1};
    require(!reader.read(context_at(scene.ui, 300ms)).owner, "a collapsed subtitle releases the reader");
}

void subtitle_option_gates_only_subtitles()
{
    LineScene scene;
    const auto talk = scene.ui.attach(scene.field, "FieldTalkWin", {}, {"Field_Talk_Win_C", "AT_UIFieldTalkWin"});
    scene.ui.node(talk).parent = {};
    scene.ui.attach(talk, "Txt_Speaker", "Chi-Chi");
    scene.ui.attach(talk, "Txt_Msg", "Dinner is ready!");
    Dialogue reader(scene.engine);

    scene.subtitle_option(0);
    auto focus = reader.read(context_at(scene.ui, 0ms));
    require(focus.owner == talk && focus.item == "Chi-Chi: Dinner is ready!" &&
            reader.surface() == DialogueSurface::TalkWindow,
            "subtitles switched off in the game's options are not read, the talk window still is");
    scene.subtitle_option(1);
    require(reader.read(context_at(scene.ui, 100ms)).item == "Goku: Hello there.",
            "subtitles switched on outrank the talk window");
    scene.engine->integers.clear();
    require(reader.read(context_at(scene.ui, 200ms)).item == "Goku: Hello there.",
            "an unreadable subtitle option fails open");
    Dialogue engineless;
    require(engineless.read(context_at(scene.ui, 0ms)).item == "Goku: Hello there.",
            "without an engine the subtitle option fails open");
}

void open_menu_header_yields()
{
    LineScene scene;
    const auto header = scene.ui.add({"Xcmn_Header_C"});
    Dialogue reader(scene.engine);
    require(!reader.read(context_at(scene.ui, 0ms)).owner, "a rendered menu header owns the screen");
    scene.ui.node(header).slate = std::uint8_t{1};
    require(reader.read(context_at(scene.ui, 100ms)).item == "Goku: Hello there.",
            "a parked header does not silence dialogue");
}

void pooled_subtitles_and_native_bindings()
{
    LineScene scene;
    scene.ui.node(scene.subtitles).slate = std::uint8_t{1};
    const auto pooled = scene.ui.add({"Xcmn_Subtitles_C", "ATUISubtitles"});
    scene.ui.attach(pooled, "Txt_Name", "Narrator");
    scene.ui.attach(pooled, "Txt_Selif", "Years have passed.");
    Dialogue reader(scene.engine);
    require(reader.read(context_at(scene.ui, 0ms)).item == "Narrator: Years have passed.",
            "a pooled subtitle copy outside the HUD pointers is read");

    FixtureUi native_ui;
    const auto native = native_ui.add({"ATUISubtitles"});
    native_ui.attach(native, "TextName", "Vegeta");
    native_ui.attach(native, "TextSelif", "Kakarot!");
    Dialogue second;
    require(second.read(context_at(native_ui, 0ms)).item == "Vegeta: Kakarot!",
            "the native UATUISubtitles bindings are read");
}

void windows_and_bubbles_keep_their_priority()
{
    FixtureUi ui;
    auto engine = std::make_shared<FakeEngine>();
    const auto field = ui.add({"AT_UIFieldManager"});
    ui.set_root(UiRoot::Field, field);
    const auto navi = ui.attach(field, "FieldNaviWin", {}, {"Field_Navi_Win_C", "AT_UIFieldNaviWin"});
    ui.node(navi).parent = {};
    ui.attach(navi, "TextBox_Name", "Krillin");
    ui.attach(navi, "TextBox_Message", "Keep training.");
    const auto talk = ui.add({"AT_UIFieldTalkWin"});
    ui.attach(talk, "TextBox_Name", "Gohan");
    ui.attach(talk, "TextBox_Message", "Dad!");

    const auto bubbles = ui.attach(field, "FieldTalkFree", {}, {"AT_UIFieldTalkFree"});
    ui.node(bubbles).parent = {};
    ui.node(bubbles).slate = std::uint8_t{4};
    const auto passive = ui.add({"AT_UIFieldTalkFreeCore"});
    ui.node(passive).slate = std::uint8_t{3};
    ui.attach(passive, "TextBox", "Passive bubble");
    const auto spent = ui.add({"AT_UIFieldTalkFreeCore"});
    ui.attach(spent, "TextBox", "Spent bubble");
    engine->predicates[{spent.index, "IsEnd"}] = true;
    const auto faded = ui.add({"AT_UIFieldTalkFreeCore"});
    ui.attach(faded, "TextBox", "Faded bubble");
    engine->floats[{faded.index, "RenderOpacity"}] = 0.01f;
    const auto live = ui.add({"AT_UIFieldTalkFreeCore"});
    ui.attach(live, "TextBox", "Beast meat is <span color=\"#ffba00ff\">tasty</>.");
    engine->predicates[{live.index, "IsEnd"}] = false;
    ui.node(bubbles).arrays["EventSpeechWidgetArray"] = {passive, spent};
    ui.node(bubbles).arrays["FreeTalkWidgetAry"] = {faded, live};

    Dialogue reader(engine);
    require(reader.read(context_at(ui, 0ms)).item == "Gohan: Dad!", "the talk window outranks the navi call");
    ui.node(talk).slate = std::uint8_t{1};
    auto focus = reader.read(context_at(ui, 100ms));
    require(focus.item == "Krillin: Keep training." && reader.surface() == DialogueSurface::NaviWindow,
            "the navi call reads its native bindings");
    ui.node(navi).slate = std::uint8_t{1};
    focus = reader.read(context_at(ui, 200ms));
    require(focus.owner == live && focus.item == "Beast meat is <span color=\"#ffba00ff\">tasty</>." &&
            reader.surface() == DialogueSurface::Bubble,
            "only a Visible, unfaded, unfinished bubble is read");

    engine->predicates.erase({live.index, "IsEnd"});
    ui.node(live).parent = bubbles;
    ui.node(bubbles).slate = std::uint8_t{4};
    require(reader.read(context_at(ui, 300ms)).owner == live,
            "an unreadable IsEnd falls back to the on-screen test");
    ui.node(bubbles).slate = std::uint8_t{1};
    require(!reader.read(context_at(ui, 400ms)).owner, "a collapsed bubble host is not read");
}

void same_line_is_not_repeated()
{
    LineScene scene;
    Dialogue reader(scene.engine);
    Root root(reader);
    require(says(root.poll(context_at(scene.ui, 0ms)), "Goku: Hello there."), "a new line is spoken");
    require(root.poll(context_at(scene.ui, 100ms)).empty(), "a lingering line is not repeated");

    const auto pooled = scene.ui.add({"Xcmn_Subtitles_C", "ATUISubtitles"});
    scene.ui.attach(pooled, "Txt_Name", "Goku");
    scene.ui.attach(pooled, "Txt_Selif", "Hello there.");
    scene.ui.node(scene.subtitles).slate = std::uint8_t{1};
    require(root.poll(context_at(scene.ui, 200ms)).empty(),
            "another pooled copy showing the same line does not repeat it");
    scene.ui.node(scene.ui.child(pooled, "Txt_Selif")).label = "Let's go!";
    require(says(root.poll(context_at(scene.ui, 300ms)), "Goku: Let's go!"), "the next line is spoken");
    require(says(root.poll(context_at(scene.ui, 400ms), ReadRequest::Repeat), "Goku: Let's go!"),
            "a repeat request reads the visible line");
    scene.ui.node(pooled).slate = std::uint8_t{1};
    require(root.poll(context_at(scene.ui, 500ms)).empty(), "no line, no speech");
    scene.ui.node(pooled).slate = std::uint8_t{0};
    require(says(root.poll(context_at(scene.ui, 600ms)), "Goku: Let's go!"),
            "a line that closes and reopens is a new event");
}

void choice_outranks_dialogue_and_reads_once()
{
    ChoiceScene scene;
    // Markup is the dispatcher formatter's business. Keep this prompt plain.
    scene.ui.node(scene.message).label = "Go home now?";
    const auto hud = scene.ui.add({"AT_GameHUD"});
    scene.ui.set_root(UiRoot::Hud, hud);
    const auto talk = scene.ui.add({"AT_UIFieldTalkWin"});
    scene.ui.attach(talk, "TextBox_Name", "Gohan");
    scene.ui.attach(talk, "TextBox_Message", "Shall we head home?");
    Dialogue reader(scene.engine);
    Root root(reader);
    require(says(root.poll(context_at(scene.ui, 0ms)), "Go home now?, Yes"),
            "entering a choice speaks the prompt and the highlighted option together");
    scene.alpha(0.0f, 1.0f);
    require(says(root.poll(context_at(scene.ui, 100ms)), "No"), "moving speaks only the option");
    require(root.poll(context_at(scene.ui, 200ms)).empty(), "an unchanged choice stays quiet");
    scene.ui.node(scene.window).slate = std::uint8_t{1};
    require(says(root.poll(context_at(scene.ui, 300ms)), "Gohan: Shall we head home?"),
            "closing the choice hands the screen back to the talk window");
}

// ---- voiced lines ------------------------------------------------------------------

// A faithful fake of the original executable's voice and scene records.
struct VoiceWorld {
    static constexpr std::uintptr_t base = 0x1'4000'0000;
    static constexpr std::uintptr_t pool = 0x2'0000'0000;
    static constexpr std::uintptr_t player = 0x3'0000'0000;
    static constexpr std::uintptr_t acb = 0x3'1000'0000;
    static constexpr std::uintptr_t queue = 0x3'2000'0000;
    static constexpr std::uintptr_t strings = 0x3'3000'0000;
    static constexpr std::int32_t token = (2 << 16) | 5;
    static constexpr std::uintptr_t record = pool + 2 * 0x110;

    LineScene& scene;
    ObjectRef voice, adx, sheet, library, manager;

    explicit VoiceWorld(LineScene& owner) : scene(owner)
    {
        auto& ui = scene.ui;
        auto& engine = *scene.engine;
        engine.base = base;
        for (const auto& signature : voice_code_signatures()) engine.bytes(base + signature.rva, signature.bytes);
        for (const auto& signature : scene_code_signatures()) engine.bytes(base + signature.rva, signature.bytes);
        engine.region(base + 0x5CD9710, 16);
        engine.put(base + 0x5CD9710, std::int32_t{8});
        engine.put(base + 0x5CD9718, std::uint64_t{pool});
        engine.region(pool, 8 * 0x110);
        engine.put(record + 0x38, std::int32_t{5});
        engine.put(record + 0x70, std::uint64_t{player});
        engine.put(record + 0x98, std::uint32_t{1});
        engine.put(record + 0x98 + 8, std::uint64_t{acb});
        cue(0);

        voice = ui.attach(scene.instance, "VoicePlayer", {}, {"VoicePlayer"});
        ui.put(voice, 0x34, std::int32_t{0});
        ui.put(voice, 0x38, token);
        const auto sound = ui.attach(scene.instance, "SndManager", {}, {"ATSndManager"});
        adx = ui.attach(sound, "m_adx2Mng", {}, {"CFSoundADX"});
        ui.put(adx, 0xC0, std::uint64_t{player});

        constexpr std::string_view asset = "/Game/Sound/Voice/en/V_MAIN_C01.V_MAIN_C01";
        sheet = ui.add({"SoundAtomCueSheet"}, std::string(asset));
        ui.put(sheet, 0xF0, std::uint64_t{acb});
        fstring(sheet, 0xC8, strings, u"V_MAIN_C01");
        fstring(sheet, 0x30, strings + 0x100, u"Sound/Voice/en/V_MAIN_C01");

        engine.messages["C01_000_0100"] = "Hello  there.";
        engine.messages["Cpl011A"] = "<span>Goku</>";

        library = ui.add({"AT_BlueprintFunctionLibrary"}, "/Script/AT.Default__AT_BlueprintFunctionLibrary");
        manager = ui.add({"ATDemoManageComponent"});
        engine.getters[{library.index, "GetDemoManageComponent"}] = manager;
        ui.put(manager, 0x170, std::uint64_t{queue});
        ui.put(manager, 0x178, std::int32_t{1});
        ui.put(manager, 0x17C, std::int32_t{4});
        ui.put(manager, 0x180, std::uint64_t{0});
        ui.put(manager, 0x188, std::int32_t{0});
        ui.put(manager, 0x192, std::uint8_t{0});
        ui.put(manager, 0x197, std::uint8_t{0});
        engine.region(queue, 0x18);
        engine.put(queue, std::uint64_t{0x1234});
        scene_type(3);
        engine.put(queue + 0x09, std::uint8_t{1});
        engine.put(queue + 0x10, std::uint8_t{1});
    }

    void cue(std::int32_t id) { scene.engine->put(record + 0x98 + 16, id); }
    void scene_type(std::uint8_t type) { scene.engine->put(queue + 0x08, type); }
    void next_scene(std::uint64_t name) { scene.engine->put(queue, name); }
    void retire_clip() { scene.ui.put(voice, 0x38, token + 2); }

    void fstring(const ObjectRef& owner, std::uint32_t offset, std::uintptr_t address, std::u16string_view text)
    {
        auto& engine = *scene.engine;
        engine.region(address, (text.size() + 1) * 2);
        for (std::size_t i = 0; i < text.size(); ++i) engine.put(address + i * 2, text[i]);
        engine.put(address + text.size() * 2, char16_t{});
        const UnrealArray header{address, static_cast<std::int32_t>(text.size() + 1),
                                 static_cast<std::int32_t>(text.size() + 1)};
        scene.ui.put(owner, offset, header);
    }
};

void verified_voice_lines_are_left_to_the_game()
{
    LineScene scene;
    VoiceWorld world(scene);
    Dialogue reader(scene.engine);
    Root root(reader);
    require(root.poll(context_at(scene.ui, 0ms)).empty() && reader.voiced() &&
            reader.voice_reason() == "sentence_match",
            "a cutscene line whose verified clip is playing is not spoken over");
    require(says(root.poll(context_at(scene.ui, 100ms), ReadRequest::Repeat), "Goku: Hello there."),
            "an explicit repeat still reads a voiced line");
    world.retire_clip();
    require(root.poll(context_at(scene.ui, 200ms)).empty() && reader.voiced(),
            "a clip ending under the same occurrence does not echo the consumed line");
    world.next_scene(0x5678);
    require(says(root.poll(context_at(scene.ui, 300ms)), "Goku: Hello there.") && !reader.voiced(),
            "a new scene with the identical sentence and no clip is a new occurrence and is read");

    scene.ui.node(scene.body).label = "Let's go!";
    require(says(root.poll(context_at(scene.ui, 400ms)), "Goku: Let's go!"), "an unvoiced line is read");
}

void voice_evidence_must_match_exactly()
{
    {
        LineScene scene;
        VoiceWorld world(scene);
        scene.engine->messages["C01_000_0100"] = "Hello there!";
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced() && reader.voice_reason() == "sentence_mismatch",
                "a clip of a different sentence does not silence the line");
    }
    {
        LineScene scene;
        VoiceWorld world(scene);
        scene.ui.node(scene.speaker).label = "Gohan";
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced() && reader.voice_reason() == "speaker_mismatch",
                "the same words from another speaker are read");
    }
    {
        LineScene scene;
        VoiceWorld world(scene);
        scene.ui.node(scene.speaker).slate = std::uint8_t{1};
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced() && reader.voice_reason() == "speaker_unavailable",
                "a line without a visible speaker is read");
    }
    {
        LineScene scene;
        VoiceWorld world(scene);
        world.cue(999'999);
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced() && reader.voice_reason() == "cue_unverified", "an uncatalogued cue is read");
    }
    {
        LineScene scene;
        VoiceWorld world(scene);
        world.fstring(world.sheet, 0xC8, VoiceWorld::strings + 0x200, u"V_MAIN_C02");
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced() && reader.voice_reason() == "voice_unknown",
                "a cue sheet whose own name disagrees is never trusted");
    }
    {
        LineScene scene;
        VoiceWorld world(scene);
        scene.engine->put(VoiceWorld::record + 0x38, std::int32_t{7});
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced() && reader.voice_reason() == "voice_unknown",
                "a stale CRI token is not evidence");
    }
    {
        LineScene scene;
        VoiceWorld world(scene);
        scene.engine->put(VoiceWorld::record + 0x70, std::uint64_t{VoiceWorld::player + 8});
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced(), "a record owned by another player is not evidence");
    }
}

void shared_subtitles_need_an_in_engine_general_scene()
{
    {
        LineScene scene;
        VoiceWorld world(scene);
        world.scene_type(1);
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced() && reader.voice_reason() == "active_other_demo",
                "a voiced subtitle outside a GENERAL demo is read");
    }
    {
        LineScene scene;
        VoiceWorld world(scene);
        const auto actor = scene.ui.add({"PreRenderDemoActor"});
        const auto player = scene.ui.attach(actor, "ManaPlayer", {}, {"ManaComponent"});
        scene.engine->predicates[{player.index, "IsPlaying"}] = true;
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(!reader.voiced() && reader.voice_reason() == "movie_playing", "a playing movie vetoes suppression");
        scene.engine->predicates.erase({player.index, "IsPlaying"});
        scene.ui.node(scene.body).label = "Next line.";
        scene.engine->messages["C01_000_0100"] = "Next line.";
        reader.read(context_at(scene.ui, 100ms));
        require(!reader.voiced() && reader.voice_reason() == "movie_state_unknown",
                "an unreadable movie state never proves a scene");
    }
    {
        LineScene scene;
        VoiceWorld world(scene);
        scene.ui.node(scene.subtitles).slate = std::uint8_t{1};
        const auto talk = scene.ui.attach(scene.field, "FieldTalkWin", {}, {"AT_UIFieldTalkWin"});
        scene.ui.node(talk).parent = {};
        scene.ui.attach(talk, "Txt_Speaker", "Goku");
        scene.ui.attach(talk, "Txt_Msg", "Hello there.");
        world.scene_type(1);
        Dialogue reader(scene.engine);
        reader.read(context_at(scene.ui, 0ms));
        require(reader.voiced() && reader.surface() == DialogueSurface::TalkWindow,
                "a voiced talk window line does not need a cutscene");
    }
}

void probes_are_exact_per_edition()
{
    FixtureUi ui(true);
    auto engine = std::make_shared<FakeEngine>();
    const auto hud = ui.add({"AT_GameHUD"});
    ui.set_root(UiRoot::Hud, hud);
    const auto subtitles = ui.attach(hud, "Subtitles", {}, {"ATUISubtitles"});
    ui.node(subtitles).parent = {};
    ui.attach(subtitles, "TextName", "Goku");
    ui.attach(subtitles, "TextSelif", "Hello there.");
    engine->base = VoiceWorld::base;
    Dialogue reader(engine);
    require(reader.read(context_at(ui, 0ms)).item == "Goku: Hello there." && !reader.voiced() &&
            reader.voice_reason() == "unsupported_build" && engine->copies == 0 && engine->message_calls == 0,
            "HD never reads the original executable's fixed records");

    LineScene scene;
    VoiceWorld world(scene);
    scene.engine->bytes(VoiceWorld::base + voice_code_signatures().front().rva,
                        std::string(voice_code_signatures().front().bytes.size(), '\xcc'));
    Dialogue original(scene.engine);
    original.read(context_at(scene.ui, 0ms));
    require(!original.voiced() && original.voice_reason() == "voice_unknown",
            "a changed executable disables the voice probe and keeps reading");
}

// ---- scene cue hold ------------------------------------------------------------------

void scene_hold_follows_the_minimap()
{
    SceneHold hold;
    const auto at = [](auto elapsed) { return Clock::time_point{} + elapsed; };
    hold.observe(DialogueSurface::Subtitles, true, at(0ms));
    require(!hold.muted(at(0ms)), "subtitles during free roam are party chatter and keep the cues");
    hold.observe(DialogueSurface::TalkWindow, false, at(100ms));
    require(!hold.muted(at(100ms)), "an overworld talk window keeps the cues");
    hold.observe(DialogueSurface::Subtitles, false, at(200ms));
    require(hold.muted(at(200ms)), "a cutscene line with the minimap down mutes the cues");
    for (auto elapsed = 600ms; elapsed <= 2600ms; elapsed += 400ms)
        hold.observe(DialogueSurface::None, false, at(elapsed));
    require(hold.muted(at(2600ms)), "the hold bridges a two-second gap between lines while the minimap stays down");
    hold.observe(DialogueSurface::None, true, at(2700ms));
    require(hold.muted(at(2700ms)), "the first free-roam poll does not release the scene yet");
    hold.observe(DialogueSurface::Subtitles, true, at(2900ms));
    require(hold.muted(at(2900ms)), "a line in free roam does not extend the scene");
    hold.observe(DialogueSurface::None, true, at(3100ms));
    require(!hold.muted(at(3100ms)), "free roam for the hold releases the cues");
    hold.observe(DialogueSurface::NaviWindow, false, at(4000ms));
    require(hold.muted(at(4499ms)), "a navi call with the minimap down is a scene");
    require(!hold.muted(at(4500ms)), "without polls the hold decays on its own");
    hold.observe(DialogueSurface::NaviWindow, false, at(5000ms));
    hold.clear();
    require(!hold.muted(at(5000ms)), "clear releases the hold");

    LineScene scene;
    Dialogue reader(scene.engine);
    reader.read(context_at(scene.ui, 0ms, false));
    require(reader.cue_mute(Clock::time_point{} + 100ms), "the reader arms the hold from a cutscene line");
    reader.reset();
    require(reader.cue_mute(Clock::time_point{} + 100ms), "reset does not hard-unmute a running scene");
}

void catalog_is_complete()
{
    std::size_t total = 0;
    for (const auto& bank : voice_catalog()) total += bank.cues.size();
    require(voice_catalog().size() == 3 && total == 3946, "the catalog carries every verified cue");
    require(voice_catalog()[0].cues.size() == 1009 && voice_catalog()[1].cues.size() == 1700 &&
            voice_catalog()[2].cues.size() == 1237, "each bank carries its verified cues");
    const auto first = find_voice_cue("/Game/Sound/Voice/en/V_MAIN_C01.V_MAIN_C01", "V_MAIN_C01", 0);
    require(first && std::string_view(first->message) == "C01_000_0100" &&
            std::string_view(first->speaker) == "Cpl011A", "the first cue maps to its IDs");
    const auto narrator = find_voice_cue("/Game/Sound/Voice/en/V_MAIN_C02.V_MAIN_C02", "V_MAIN_C02", 0);
    require(narrator && std::string_view(narrator->speaker) == "Nar001", "C02 starts with the narrator");
    const auto last = find_voice_cue("/Game/Sound/Voice/en/V_MAIN_SUB.V_MAIN_SUB", "V_MAIN_SUB", 1554);
    require(last && std::string_view(last->message) == "Sub_Npc043_01_01_0591", "the last cue maps to its IDs");
    require(!find_voice_cue("/Game/Sound/Voice/en/V_MAIN_C01.V_MAIN_C01", "V_MAIN_C02", 0),
            "a bank name that disagrees with its asset is not trusted");
    require(!find_voice_cue("/Game/Sound/Voice/ja/V_MAIN_C01.V_MAIN_C01", "V_MAIN_C01", 0),
            "unverified audio languages are not in the catalog");
    require(!find_voice_cue("/Game/Sound/Voice/en/V_MAIN_C01.V_MAIN_C01", "V_MAIN_C01", 38),
            "a gap in the verified cues stays unverified");
    std::size_t signature_bytes = 0;
    for (const auto& signature : voice_code_signatures()) signature_bytes += signature.bytes.size();
    require(voice_code_signatures().size() == 3 && signature_bytes == 52 + 37 + 50,
            "the voice code signatures keep their embedded zero bytes");
    signature_bytes = 0;
    for (const auto& signature : scene_code_signatures()) signature_bytes += signature.bytes.size();
    require(scene_code_signatures().size() == 8 && signature_bytes == 42 + 163 + 28 + 8 + 20 + 47 + 31 + 26,
            "the scene code signatures keep their embedded zero bytes");
}

}

int main()
{
    choice_reads_prompt_and_highlighted_option();
    choice_waits_for_the_highlight_before_the_legacy_fallback();
    choice_reads_standalone_rows_and_quest_prompt();
    choice_highlight_falls_back_to_visibility_and_animation();
    subtitles_read_speaker_and_line();
    subtitle_option_gates_only_subtitles();
    open_menu_header_yields();
    pooled_subtitles_and_native_bindings();
    windows_and_bubbles_keep_their_priority();
    same_line_is_not_repeated();
    choice_outranks_dialogue_and_reads_once();
    verified_voice_lines_are_left_to_the_game();
    voice_evidence_must_match_exactly();
    shared_subtitles_need_an_in_engine_general_scene();
    probes_are_exact_per_edition();
    scene_hold_follows_the_minimap();
    catalog_is_complete();
    std::cout << "Dialogue fixtures passed\n";
}
