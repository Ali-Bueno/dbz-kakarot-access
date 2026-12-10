#include "../notices.h"

#include <cstdlib>
#include <iostream>
#include <map>

using namespace kakarot;
using namespace kakarot::native;
using namespace std::chrono_literals;

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

struct FixtureUi final : Ui {
    struct Node {
        ObjectRef ref;
        std::string type;
        std::string label;
        bool shown{true};
        bool opaque{true};
        std::map<std::string, ObjectRef, std::less<>> members;
        std::map<std::string, std::vector<ObjectRef>, std::less<>> lists;
    };
    std::map<std::uint32_t, Node> state;
    ObjectRef field;

    ObjectRef add(std::string type, std::string label = {})
    {
        const auto id = static_cast<std::uint32_t>(1 + state.size());
        const ObjectRef ref{id, id * 0x1000u, 1, 1, id};
        state.emplace(id, Node{ref, std::move(type), std::move(label)});
        return ref;
    }
    ObjectRef attach(ObjectRef host, std::string_view name, std::string label = {})
    {
        const auto ref = add("Widget", std::move(label));
        node(host).members.emplace(name, ref);
        return ref;
    }
    // A panel slot: widget.Slot.Parent = panel, as UMG lays a widget into a panel.
    void place(ObjectRef widget, ObjectRef panel)
    {
        const auto slot = add("PanelSlot");
        node(slot).members.emplace("Parent", panel);
        node(widget).members.emplace("Slot", slot);
    }
    Node& node(ObjectRef ref) { return state.at(ref.index); }
    const Node& node(ObjectRef ref) const { return state.at(ref.index); }
    bool hd() const override { return false; }
    bool live(const ObjectRef& ref) const override
    {
        const auto found = state.find(ref.index);
        return ref && found != state.end() && found->second.ref == ref;
    }
    ObjectRef root(UiRoot id) override { return id == UiRoot::Field ? field : ObjectRef{}; }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view type) override
    {
        std::vector<ObjectRef> result;
        for (const auto& [id, object] : state)
            if (object.type == type) result.push_back(object.ref);
        return result;
    }
    ObjectRef child(const ObjectRef& owner, std::string_view name) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).members.find(name);
        return found == node(owner).members.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view name) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).lists.find(name);
        return found == node(owner).lists.end() ? std::vector<ObjectRef>{} : found->second;
    }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::string property_text(const ObjectRef&, std::string_view) override { return {}; }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef& owner) override { return live(owner) ? node(owner).type : ""; }
    std::string path(const ObjectRef&) override { return {}; }
    std::string text(const ObjectRef& owner) override { return live(owner) ? node(owner).label : ""; }
    std::optional<std::uint8_t> visibility(const ObjectRef& owner) override
    {
        return on_screen(owner) ? std::uint8_t{0} : std::uint8_t{1};
    }
    bool on_screen(const ObjectRef& ref) override { return live(ref) && node(ref).shown; }
    bool rendered(const ObjectRef& ref) override { return on_screen(ref) && node(ref).opaque; }
    bool read_bytes(const ObjectRef&, std::uint32_t, std::span<std::byte>) const override { return false; }
};

void credits_wait_for_the_faded_panel(const Language& language)
{
    FixtureUi ui;
    Notices notices;
    const auto host = ui.add("Quest_Main_Telop_C");
    const auto fader = ui.attach(host, "All_Quest_Main_Telop");
    const auto column = ui.add("VerticalBox");
    ui.place(column, fader);
    const auto row = ui.attach(host, "Telop_Txt_L_Top00");
    ui.place(row, column);
    ui.attach(row, "Txt_Caption", "Son Goku");
    ui.attach(row, "Txt_Name", "Masako Nozawa");

    auto now = Clock::time_point{} + 1h;
    ui.node(fader).opaque = false;
    require(notices.read({ui, language, now}, Notice::Telop).announcements.empty(),
            "a credit filled in while its panel is faded out stays silent");
    now += 50ms;
    ui.node(fader).opaque = true;
    const auto shown = notices.read({ui, language, now}, Notice::Telop);
    require(shown.announcements.size() == 1 && shown.announcements[0].find("Masako Nozawa") != std::string::npos,
            "the credit is read once its panel fades in");

    // A panel the reader cannot place on screen is "don't know": fail open.
    Notices fresh;
    ui.node(fader).shown = false;
    ui.node(fader).opaque = false;
    require(!fresh.read({ui, language, now}, Notice::Telop).announcements.empty(),
            "an unplaceable panel does not silence the credits");
}

void place_banner_is_read_once_per_entry(const Language& language)
{
    FixtureUi ui;
    Notices notices;
    ui.field = ui.add("AT_UIFieldManager");
    const auto banner = ui.attach(ui.field, "InfoArea");
    ui.attach(banner, "TextBox_Area", "Lacco Village");

    auto now = Clock::time_point{} + 1h;
    // Polls every 100 ms for the given time; returns every line spoken.
    const auto watch = [&](Clock::duration span) {
        std::vector<std::string> heard;
        for (const auto end = now + span; now < end; now += 100ms) {
            const auto focus = notices.read({ui, language, now}, Notice::Place);
            notices.announced(Notice::Place, focus);
            heard.insert(heard.end(), focus.announcements.begin(), focus.announcements.end());
        }
        return heard;
    };
    require(watch(200ms).empty(), "a banner flashed for two polls stays silent");
    ui.node(banner).shown = false;
    require(watch(3s).empty(), "a hidden banner says nothing");
    ui.node(banner).shown = true;
    const auto entered = watch(2s);
    require(entered.size() == 1 && entered[0] == "Lacco Village", "the place name is read once it settles");
    ui.node(banner).shown = false;
    watch(3s);
    ui.node(banner).shown = true;
    require(watch(1s).size() == 1, "entering the place again reads it again");
}

void a_finished_side_quest_reads_its_rewards(const Language& language)
{
    FixtureUi ui;
    Notices notices;
    const auto host = ui.add("Quest_Sub_C");
    const auto panel = ui.attach(host, "Canvas_PnlQuest");
    for (const auto& [name, label] : {std::pair{"TextBox_Title", "Roshi's Most Prized Possession"},
                                      {"TextBox_Detail", "Find Master Roshi's book."},
                                      {"TextBox_RewardTitle", "Story Rewards"}})
        ui.place(ui.attach(host, name, label), panel);
    for (const auto& [name, amount] : {std::pair{"EXP", "44"}, {"Adult Magazine", "x1"}, {"", ""}}) {
        const auto row = ui.add("List_Parts_C");
        ui.attach(row, "TextBox_Name", name);
        ui.attach(row, "TextBox_Num", amount);
        ui.node(host).lists["UIListParts_List"].push_back(row);
    }
    auto now = Clock::time_point{} + 1h;
    const auto watch = [&](Clock::duration span) {
        std::vector<std::string> heard;
        for (const auto end = now + span; now < end; now += 100ms) {
            const auto focus = notices.read({ui, language, now}, Notice::QuestWindow);
            notices.announced(Notice::QuestWindow, focus);
            heard.insert(heard.end(), focus.announcements.begin(), focus.announcements.end());
        }
        return heard;
    };
    require(watch(1400ms).empty(), "a quest being offered is left to its Yes/No question");
    const auto heard = watch(5s);
    require(heard.size() == 3 && heard[0] == "Roshi's Most Prized Possession" &&
            heard[1] == "Find Master Roshi's book." && heard[2] == "Story Rewards, EXP 44, Adult Magazine x1",
            "the finished quest reads its title, description and rewards once");

    // The closed window keeps its text behind a faded panel.
    Notices fresh;
    ui.node(panel).opaque = false;
    for (unsigned i = 0; i < 40; ++i) {
        const auto focus = fresh.read({ui, language, now += 100ms}, Notice::QuestWindow);
        require(focus.announcements.empty(), "a faded quest window is not read");
    }
}

}

int main(int argc, char** argv)
{
    require(argc == 2, "pass the mod language directory");
    Language language;
    require(language.load(argv[1], "en"), "failed to load English mod strings");
    credits_wait_for_the_faded_panel(language);
    place_banner_is_read_once_per_entry(language);
    a_finished_side_quest_reads_its_rewards(language);
    std::cout << "Notice fixtures passed\n";
}
