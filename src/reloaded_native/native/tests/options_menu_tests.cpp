#include "../options_menus.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>

namespace {

using namespace kakarot;
using namespace kakarot::native;
using namespace std::chrono_literals;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

class OptionUi final : public Ui {
public:
    struct Node {
        std::string kind;
        std::string label;
        std::uint8_t visibility{};
        bool painted{true};
        std::map<std::string, ObjectRef, std::less<>> members;
        std::map<std::string, std::vector<ObjectRef>, std::less<>> lists;
        std::map<std::uint32_t, std::int32_t> raw_words;
    };

    ObjectRef add(std::string kind = {}, std::string text = {})
    {
        const auto index = static_cast<std::uint32_t>(nodes.size() + 1);
        nodes.emplace(index, Node{std::move(kind), std::move(text), 0, true, {}, {}, {}});
        return {index, 0x1000u + index * 0x1000u, 1, 1, index};
    }

    ObjectRef member(const ObjectRef& owner, std::string_view name, std::string text = {})
    {
        const auto result = add({}, std::move(text));
        node(owner).members.emplace(name, result);
        return result;
    }

    Node& node(const ObjectRef& object) { return nodes.at(object.index); }
    bool hd() const override { return hd_mode; }
    bool live(const ObjectRef& object) const override { return object && nodes.contains(object.index); }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    ObjectRef root(UiRoot id) override { return id == UiRoot::Windows ? windows : ObjectRef{}; }
    std::vector<ObjectRef> instances(std::string_view kind) override
    {
        std::vector<ObjectRef> result;
        for (const auto& [index, candidate] : nodes) {
            if (candidate.kind == kind) result.push_back({index, 0x1000u + index * 0x1000u, 1, 1, index});
        }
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
    std::string property_text(const ObjectRef& object, std::string_view key) override
    {
        return key == "Text" ? text(object) : std::string{};
    }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef& object) override { return live(object) ? node(object).kind : ""; }
    std::string path(const ObjectRef& object) override
    {
        return live(object) ? "/Engine/Transient.Widget_" + std::to_string(object.index) : "";
    }
    std::string text(const ObjectRef& object) override { return live(object) ? node(object).label : ""; }
    std::optional<std::uint8_t> visibility(const ObjectRef& object) override
    {
        return live(object) ? std::optional{node(object).visibility} : std::nullopt;
    }
    bool on_screen(const ObjectRef& object) override
    {
        return live(object) && (node(object).visibility == 0 ||
                                node(object).visibility == 3 || node(object).visibility == 4);
    }
    bool rendered(const ObjectRef& object) override { return on_screen(object) && node(object).painted; }
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset, std::span<std::byte> output) const override
    {
        if (!live(owner) || output.size() != sizeof(std::int32_t)) return false;
        const auto& words = nodes.at(owner.index).raw_words;
        const auto entry = words.find(offset);
        if (entry == words.end()) return false;
        std::memcpy(output.data(), &entry->second, output.size());
        return true;
    }

    ObjectRef windows;
    bool hd_mode{};
    std::map<std::uint32_t, Node> nodes;
};

ObjectRef gauge(OptionUi& ui, const ObjectRef& row, int level)
{
    const auto gauge = ui.member(row, "Bar03Gauge");
    for (int i = 0; i < 20; ++i) {
        std::string name = "Ins_System_On";
        if (i < 10) name += "0";
        name += std::to_string(i);
        const auto segment = ui.member(gauge, name);
        ui.node(segment).visibility = i < level ? 0 : 1;
    }
    return gauge;
}

void option_rows(bool hd)
{
    OptionUi ui;
    ui.hd_mode = hd;
    Language language;
    OptionsMenus menus;
    ReadContext context{ui, language, {}};

    const auto host = ui.add("Start_Option_C");
    const auto tab = ui.member(host, "TextBox_Category", "Audio");
    const auto list = ui.member(host, "UIXlistOption");
    const auto music = ui.add();
    const auto effects = ui.add();
    ui.node(list).lists["ListPlateCtn"] = {music, effects};
    const auto music_label = ui.member(music, "ListText", "Music Volume");
    const auto effects_label = ui.member(effects, "ListText", "Sound Effects Volume");
    const auto music_cursor = ui.member(music, "CursorFade");
    const auto effects_cursor = ui.member(effects, "CursorFade");
    ui.node(effects_cursor).visibility = 1;
    gauge(ui, music, 5);
    const auto effects_gauge = gauge(ui, effects, 12);

    const auto first = menus.options(context);
    require(first.owner == host && first.screen == "Audio" && first.item == "Music Volume" &&
            first.value == "25%", "music slider did not use its rendered segments");

    ui.node(music_cursor).visibility = 1;
    ui.node(effects_cursor).visibility = 0;
    const auto second = menus.options(context);
    require(second.item == "Sound Effects Volume" && second.value == "60%" &&
            first.selection_key != second.selection_key, "effects slider did not follow its own selection and gauge");

    ui.node(tab).label = "Graphics";
    ui.node(effects_label).label = "Shadow Quality";
    ui.node(effects_gauge).visibility = 1;
    const auto mode = ui.member(effects, "ModeText", "High");
    const auto stale = ui.member(mode, "ExMainTxt", R"(<inputicon KeyConfigId="KeyConfig_Controller_Btn_X"/>)");
    ui.node(stale).visibility = 1;
    const auto arrow = ui.member(effects, "ArrowRight");
    const auto graphics = menus.options(context);
    require(graphics.screen == "Graphics" && graphics.item == "Shadow Quality" && graphics.value == "High",
            "switching tabs retained a pooled audio gauge or hidden binding");

    ui.node(arrow).visibility = 1;
    require(menus.options(context).value.empty(), "an action row reported its previous adjustable value");

    ui.windows = ui.add();
    const auto confirm = ui.member(ui.windows, "SystemWindowCore");
    const auto choice = ui.add();
    ui.member(choice, "Txt_Choice", "Yes");
    ui.node(confirm).lists["WL_TextPlateCtn"] = {choice};
    require(!menus.options(context).owner, "Options answered underneath its visible confirmation window");
    ui.node(confirm).visibility = 1;
    require(menus.options(context).owner == host, "a parked confirmation window blocked Options");

    const auto help = ui.add("Xcmn_Keyhelp_C");
    ui.member(help, "Txt_Helpmsg_Main", "Apply settings");
    ui.member(effects, "EnterText", "Save changes");
    ui.node(music_label).label = "Shadow Quality";
    require(menus.options(context).item == "Save changes", "the overflow duplicate hid the apply action");
    ui.node(effects_cursor).visibility = 1;
    require(menus.options(context).item.empty(), "a single highlight gap guessed an apply action");
    require(menus.options(context).item == "Save changes", "the rendered apply action never settled");
}

void tutorial_topics()
{
    OptionUi ui;
    Language language;
    OptionsMenus menus;
    ReadContext context{ui, language, {}};
    const auto host = ui.add("AT_UIStartTips");
    const auto category = ui.member(host, "TextBox_Category", "Adventure");
    const auto list = ui.member(host, "UIXlistTutorial");
    const auto previous = ui.add();
    const auto selected = ui.add();
    ui.node(list).lists["ListPlateCtn"] = {previous, selected};
    ui.member(previous, "Txt_List", "Start a Story");
    ui.member(selected, "ListText", "Explore a New Region");
    const auto old_cursor = ui.member(previous, "CursorFade");
    const auto new_cursor = ui.member(selected, "Ins_Cursor_Fad");
    ui.node(old_cursor).visibility = 1;

    const auto focus = menus.tutorials(context);
    require(focus.owner == host && focus.screen == "Tutorial, Adventure" &&
            focus.item == "Explore a New Region", "the scrolled topic reader ignored the rendered cursor");

    ui.node(category).label = "Controls";
    ui.node(new_cursor).visibility = 1;
    ui.node(old_cursor).visibility = 0;
    require(menus.tutorials(context).screen == "Tutorial, Controls" &&
            menus.tutorials(context).item == "Start a Story", "the tutorial list kept the previous view");

    ui.node(old_cursor).visibility = 1;
    require(menus.tutorials(context).item.empty(), "the tutorial list guessed during an unpainted cursor gap");
}

void tutorial_book()
{
    OptionUi ui;
    Language language;
    OptionsMenus menus;
    ReadContext context{ui, language, {}};
    const auto host = ui.add("Tips_C");
    const auto previous = ui.member(host, "Tips_Win00");
    const auto current = ui.member(host, "Tips_Win01");
    ui.member(previous, "TextBox_Title", "Old topic");
    ui.member(current, "TextBox_Title", "Current topic");
    ui.member(current, "TextBox_Page", "9/9");
    ui.member(current, "Canvas_TextOnly");
    ui.member(current, "TextBox_TextOnly", "Use the indicated controls.");
    const auto stale = ui.member(current, "Canvas_BigImage");
    ui.member(current, "TextBox_Detail03", "Stale page body");
    ui.node(stale).visibility = 1;
    ui.node(host).raw_words = {{0x420, 1}, {0x424, 1}};

    require(menus.tips(context).screen.empty(), "the tutorial book spoke a one-poll page transition");
    const auto focus = menus.tips(context);
    require(focus.screen == "Current topic" && focus.item.empty() &&
            focus.detail == "Use the indicated controls.",
            "the original book lost its active native page or read stale text");

    ui.hd_mode = true;
    menus.reset();
    require(menus.tips(context).screen.empty(), "the HD book guessed between two painted windows");
    ui.node(previous).painted = false;
    menus.tips(context);
    require(menus.tips(context).screen == "Current topic", "the HD book lost its sole rendered window");
}

void markup_words()
{
    OptionUi ui;
    Language language;
    OptionsMenus menus;
    ReadContext context{ui, language, {}};
    const auto text = R"(<span>Press</span> <inputicon ForceIconScale="2.7" KeyConfigId="Decide"/> <inputicon id="Icon_Plus"/> <inputicon KeyConfigId="Btn_Key_Up"/>.)";
    require(menus.format_markup(context, text) == "Press Confirm plus d-pad up.",
            "the shared formatter dropped a rendered abstract button, combo, or direction");
    require(menus.glyph(context, "KeyConfig_Controller_Btn_LB") == "LB button" &&
            menus.glyph(context, "Btn_2").empty(),
            "the glyph resolver lost a named button or guessed a device-indexed button");
}

void config_input()
{
    const auto data = std::filesystem::temp_directory_path() /
        ("kakarot-config-menu-" + std::to_string(Clock::now().time_since_epoch().count()));
    Settings settings;
    require(settings.load(data), "could not initialize the mod config fixture");
    Language language;
    ConfigMenu menu;
    const auto now = Clock::now();
    const ControllerSnapshot chord{true, 0x0040, 0x0080};
    require(menu.step(chord, settings, now, true, true, false) == ConfigEvent::None &&
            !menu.owns_pad(), "another modal did not reserve the controller");
    require(menu.step(chord, settings, now, true, false, false) == ConfigEvent::Opened &&
            menu.owns_pad() && menu.repeat(settings, language) == "Audio cues, on",
            "the config menu missed the latched chord or initial option");
    require(menu.step({true, 0, 0x0002}, settings, now, true, false, false) == ConfigEvent::Selection &&
            menu.option() == ConfigOption::CueVolume,
            "a native D-pad edge did not move the mod config selection");
    require(menu.step({true, 0x0004}, settings, now, true, false, false) == ConfigEvent::Changed &&
            settings.cue_volume() == 90 && menu.repeat(settings, language) == "Cue volume, 90 percent",
            "the mod menu did not persist and announce the updated cue volume");
    require(menu.step({true, 0x0004}, settings, now, true, false, false) == ConfigEvent::None &&
            settings.cue_volume() == 90, "a held D-pad direction repeated without a new input edge");
    require(menu.step({true, 0, 0x2000}, settings, now, true, false, false) == ConfigEvent::Closed &&
            menu.owns_pad() && !menu.open(), "the config close failed to keep its pad drain");
    ControllerSnapshot trigger{true};
    trigger.lt = 30;
    menu.step(trigger, settings, now + 30ms, true, false, false);
    require(menu.owns_pad(), "the close drain released a pressed trigger to the game");
    trigger.lt = 29;
    menu.step(trigger, settings, now + 50ms, true, false, false);
    require(!menu.owns_pad(), "the close drain failed to release a neutral controller");

    std::filesystem::remove(data / "config.txt");
    std::filesystem::remove(data);
}

}

int main()
{
    option_rows(false);
    option_rows(true);
    tutorial_topics();
    tutorial_book();
    markup_words();
    config_input();
}
